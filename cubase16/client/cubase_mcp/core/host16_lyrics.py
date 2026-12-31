"""Cubase 16 lyric text, addressed by the lyric event returned by native_score."""
import re
import struct

from pydantic import BaseModel, ConfigDict
from . import host16_outcomes as outcomes, host16_reads as reads
from .host16_context import _bound
from .host16_midi_scope import Query, Target
from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

OP = "edit_midi_lyrics"


class LyricEdit426(BaseModel):
    model_config = ConfigDict(extra="forbid")
    lyric_id: str
    text: str


def lyric_rows(edits):
    def lyric(e):
        return isinstance(e, LyricEdit426) or isinstance(e, dict) and "lyric_id" in e
    if not any(map(lyric, edits)):
        return None
    if not all(map(lyric, edits)):
        raise ValueError("Use separate midi_edit_notes steps in cubase_batch for notes and lyric text.")
    result = []
    for n, raw in enumerate(edits):
        row = LyricEdit426.model_validate(raw)
        key = row.lyric_id.lower()
        if not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", key):
            raise ValueError(f"edits[{n}].lyric_id must be the id in native_score.lyrics.rows.")
        if "\x00" in row.text:
            raise ValueError(f"edits[{n}].text contains NUL.")
        try:
            units = len(row.text.encode("utf-16-le")) // 2
        except UnicodeEncodeError:
            raise ValueError(f"edits[{n}].text requires valid Unicode.") from None
        if units > 7:
            raise ValueError(f"edits[{n}].text uses {units} UTF-16 units. This short-syllable edit supports 7.")
        result.append((key, row.text))
    if len(set(key for key, _ in result)) != len(result):
        raise ValueError("Use each lyric_id once in this Part.")
    return result


def write(session, only, part, rows, checkpoint):
    at = ""
    features=(only.status.get("read_chain") or {}).get("midi_features") or {}
    if features.get("lyric_inline_v1") is not True:
        raise ValueError("This Cubase 16 bridge can read lyrics but cannot edit lyric text.")
    real = session.real
    if isinstance(part, Query):
        target = Target(real, only, part, "part", edit=True, score_siblings303=True)
        if target.when is not None:
            at = ":at=" + struct.pack(">d", target.when).hex()
        project, ref = target.project, target.ref
    else:
        project, ref, _, _ = reads._target(real, only, part, "part", edit=True)
    if session.project.id != project.id:
        raise BridgeError("The project changed while locating the Part.", outcome="not_submitted")
    session.turn.check_write()
    session.ladder.ensure(12)
    wire = f"{OP}:{project.wire}:part_ref={ref}{at}:set=" + ";".join(
        key + "," + (text.encode("utf-8").hex() or "-") for key, text in rows)
    try:
        reply = real.call(wire, writes=True, checkpoint=checkpoint, defer=False)
    except PreWriteRefusal as exc:
        reply = exc.reply
    except BridgeError as exc:
        if exc.outcome == "not_submitted" and not exc.pending_batch:
            raise
        reply = {"result_unknown": True, "error": str(exc), "id": exc.request_id}
    if not isinstance(reply, dict):
        reply = {"error": "Missing lyric edit response.", "result_unknown": True}
    out = dict(part_id=f"{project.id}.{ref}", project_id=project.id, requested_count=len(rows))
    if reply.get("id") is not None:
        out["request_id"] = str(reply["id"])
    feedback = reply.get("lyrics")
    known = (_bound(project, reply) and reply.get("expected_pid") == project.pid
             and reply.get("active_root") == project.root and reply.get("part_ref") == ref
             and not outcomes.uncertain(reply))
    if known and isinstance(feedback, list):
        out["lyrics"] = feedback
    if reply.get("ok") is False and reply.get("submitted") is False and not outcomes.uncertain(reply):
        return dict(out, status="refused", submitted=False, outcome="not_submitted",
                    failed_index=reply.get("failed_index"), error=reply.get("error") or "No lyric edit submitted.")
    if (known and (reply.get("ok") is True or reply.get("error") == "lyric_text_not_observed")
            and reply.get("independent_readback") is True and reply.get("operation")==OP
            and isinstance(feedback, list) and len(feedback)==len(rows)
            and all(isinstance(measured,dict) and measured.get("event_ref")==key
                    for (key,_),measured in zip(rows,feedback))
            and type(reply.get("submitted")) is bool):
        submitted = reply["submitted"]
        if submitted:
            session.turn.mutated = True
        differences = [i for i, ((_,want),obs) in enumerate(zip(rows,feedback))
                       if obs.get("matched") is not True or obs.get("truncated") or obs.get("text")!=want]
        out.update(status="applied" if submitted else "no_change", submitted=submitted,
                   changed_count=reply.get("changed_count"), independent_readback=True)
        out["history_ownership"]=reply.get("history_ownership") is True
        if submitted and out["history_ownership"]:
            out["undo"] = {"tool":"undo_edit","scope":"project_undo"}
        if differences or reply.get("ok") is not True:
            out.update(status="incomplete", outcome="observed_difference", automatic_retry_allowed=False,
                       unmatched_indices=differences, error=reply.get("error") or "See the actual lyric text.")
        return out
    session.turn.hold(OP,reply)
    return dict(out, status="incomplete", result_unknown=True, automatic_retry_allowed=False, do_not_replay=True,
                failed_index=reply.get("failed_index"), error=reply.get("error") or "Lyric edit outcome unknown.")
