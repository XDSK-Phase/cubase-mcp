"""16-only checks for a scoped MIDI transaction. The bridge owns history and object lifetime."""
from __future__ import annotations

from .mailbox import BridgeError
import re

_HEX=re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_TOKEN=re.compile(r"[a-fA-F0-9]{16}")


def modern(only):
    # Both capability families are present on the merged build. Earlier detail-only clients
    # did not receive the full ownership, cohort and acquisition evidence.
    chain=only.status.get("read_chain") or {}
    features=chain.get("midi_features") or {}
    return (isinstance(features,dict) and features.get("details") is True
            and features.get("expected_part") is True and "edit_acquisition_confirmed" in features
            and isinstance(chain.get("midi_part_features"),dict))


def cohort(row, ref):
    """Return a stable observed set or None for an explicitly incomplete native directory."""
    data=row.get("shared_copy")
    if isinstance(data,dict) and data.get("scanned") is False and isinstance(data.get("error"),str) and data["error"]:
        return None
    if isinstance(data,dict) and data.get("scanned") is True:
        key,ids=data.get("data_token"),data.get("cohort_part_ids")
        if (isinstance(key,str) and _HEX.fullmatch(key) and isinstance(ids,list)
                and type(data.get("cohort_size")) is int and len(ids)==data["cohort_size"]
                and ref in ids and all(isinstance(x,str) and _HEX.fullmatch(x) for x in ids)
                and len(set(ids))==len(ids) and data.get("is_shared") is (len(ids)>1)):
            return key, frozenset(ids)
    raise BridgeError("Malformed or missing Shared Copies evidence for this MIDI Part.",outcome="not_submitted")


def _host(reply,project):
    return (type(reply.get("pid")) is int and reply["pid"]==project.pid and
            type(reply.get("thread")) is int and reply["thread"]==project.thread and
            all(reply.get(key,project.root)==project.root for key in ("active_root","expected_root","project_root")))


def check_plan(edit, plan, commands):
    from .host16_follow import plan_scope
    part=plan.get("part")
    hist=plan.get("history")
    token=plan.get("expected_history")
    if (not _host(plan,edit.project) or plan.get("plan_only") is not True or plan.get("executed") is not False
            or plan.get("project_touched") is not False or plan.get("session_changed") is True
            or plan.get("one_host_undo_step") is not True or plan.get("rows")!=len(commands)
            or plan.get("stage_required") not in (3,4)
            or plan["stage_required"]==3 and (len(commands)!=1 or not commands[0].startswith(("n+,","n=,","x,")))
            or plan.get("write_level_required")!=plan["stage_required"]
            or not isinstance(part,dict) or part.get("part_id")!=edit.ref
            or part.get("events")!=len(edit.rows) or part.get("origin_tick")!=edit.origin
            or not isinstance(token,str) or not _TOKEN.fullmatch(token)
            or not isinstance(hist,dict) or hist.get("ok") is not True or hist.get("history_token")!=token
            or not plan_scope(edit, plan)):
        raise BridgeError("MIDI plan does not match the observed Part, Shared Copies or project history. "
                          "No edit was submitted.",outcome="not_submitted",request_id=plan.get("id"))


def check_receipt(edit, r, take=False):
    """The bridge compared every event of the Part with the request (host16_midi_verify.inc verify). Its verdict is taken, as 15 does
    (adapters/midi_lane_modify.py:182); only the verdict, the project and the receipt are looked at here."""
    v=r.get("part_verification")
    if not _host(r,edit.project):
        return "Cubase process or active project changed in the MIDI receipt."
    if (r.get("submitted") is not True or r.get("effect_verified") is not True or r.get("state_unknown") is True
            or not isinstance(v,dict) or v.get("all_primary_events") is not True or v.get("same_part_binding") is not True):
        return "Cubase did not confirm the MIDI effect."
    if take:   # content is the proof; there is no entry or receipt
        return None
    if any(r.get(k) is not True for k in ("history_entry_is_ours","one_host_undo_step","history_ownership")):
        return "Cubase did not confirm ownership of the MIDI Undo entry."
    rec=r.get("receipt")
    if (not isinstance(rec,dict) or type(rec.get("serial")) is not int or not 0 < rec["serial"] < 2**63
            or rec.get("undo")!=f"undo_16_midi_edit:receipt={rec['serial']}:expected_root={edit.project.root}"):
        return "The MIDI edit did not return a matching native Undo receipt."
    return None


def shared_copies_after(edit, reply):
    """"changed" when the set is not the one the Part was read with. Told, not judged: 15 does not compare it."""
    if edit.cohort is None or not isinstance(reply.get("shared_copy_after"),dict):
        return None
    try:
        observed=cohort({"shared_copy":reply["shared_copy_after"]},edit.ref)
    except BridgeError:
        return None
    return "changed" if observed not in (None,edit.cohort) else None


def undo_conflict(entry, project, reply):
    """Check native Undo evidence. Allow renewed event IDs when the host verified content."""
    if not _host(reply,project):
        return "The host or project changed during MIDI Undo."
    history=reply.get("history_before")
    top=history.get("top") if isinstance(history,dict) else None
    if isinstance(top,dict) and top.get("label")!=entry["label"]:
        return "The Undo history entry did not match the MIDI receipt."
    return None


def shared_copies_after_undo(entry, reply):
    """"changed" or "not_read" when the set is not the one before the edit. Told, not judged: 15 does not compare it."""
    if entry.get("cohort") is None:
        return None
    try:
        observed=cohort({"shared_copy":reply.get("shared_copy_after_undo")},entry["part"])
    except BridgeError:
        return "not_read"
    return None if observed==entry["cohort"] else "changed" if observed is not None else "not_read"


