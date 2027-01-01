"""C16 only. Convert an exact set of incompatible new files, never retry an edit."""
from __future__ import annotations

import os
from pathlib import Path
import re
import struct

from . import host16_contract as C, host16_outcomes as O
from .prewrite_refusals import PreWriteRefusal, attests_not_submitted

_PLAN = "WAV_project_rate_copy_required"


def _clean(r, project):
    """Only our complete pre-Pool response may produce another command."""
    return (r.get("operation") == "replace_audio_clip" and r.get("error") == _PLAN
            and r.get("failed_stage") == "source_rates" and r.get("id")
            and r.get("expected_pid") == project.pid and r.get("active_root") == project.root
            and r.get("pid", project.pid) == project.pid and r.get("thread", project.thread) == project.thread
            and r.get("project_id", project.id) == project.id and r.get("project_root", project.root) == project.root
            and attests_not_submitted(r) and not C.executed(r) and not O.uncertain(r)
            and all(r.get(k) is False for k in ("executed","submitted","effect_verified","project_touched",
                                               "pool_attempted","result_unknown","history_ownership"))
            and all(type(r.get(k)) is int and r[k]==0 for k in ("submit_count","changed_count","new_pool_clips"))
            and not any(r.get(k) for k in ("fault_stage","recovered_from_archive","session_changed",
                                            "pending_batch","pending_receipt","mutation_request_id",
                                            "receipt_preserved","one_host_undo_step","faulted","queued")))


def _plan(r, wire):
    rate, guard, name = r.get("project_sample_rate"), r.get("target_guard"), r.get("audio_folder")
    rows = r.get("rate_sources")
    if (type(rate) is not int or rate<=0 or not isinstance(name,str)
            or not isinstance(guard,str) or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}",guard)
            or not isinstance(rows,list) or not rows):
        raise ValueError("Cubase returned an incomplete project-rate copy plan.")
    folder = Path(name)
    if (not folder.is_absolute() or folder.name.lower()!="audio" or not folder.parent.is_dir()
            or folder.is_symlink() or folder.is_junction()):
        raise ValueError("The project's own Audio folder could not be confirmed.")
    paths = [bytes.fromhex(p).decode("utf-8") for p in wire]
    groups = {}
    seen = set()
    for row in rows:
        if (not isinstance(row,list) or len(row)!=3 or not all(type(n) is int for n in row)):
            raise ValueError("Invalid WAV index in the project-rate copy plan.")
        idx, first, src_rate = row
        if (not 0<=first<=idx<len(paths) or idx in seen or src_rate<=0 or src_rate==rate
                or (idx!=first and (first not in groups or groups[first][0]!=src_rate))
                or os.path.normcase(paths[idx])!=os.path.normcase(paths[first])):
            raise ValueError("The incompatible WAV list changed. No replacement was submitted.")
        seen.add(idx)
        groups.setdefault(first,(src_rate,[]))[1].append(idx)
    return rate, guard, folder, paths, groups


def _identity(path):
    t=os.stat(path,follow_symlinks=False)
    return t.st_dev, t.st_ino, t.st_size, t.st_mtime_ns, t.st_ctime_ns


def send462(s, project, command, paths, checkpoint):
    # Session16 can deliver either the wire reply or the identical first-write
    # PreWriteRefusal. A legacy rejection or a lost answer is never a copy plan.
    try:
        first = s.call(command, writes=True, checkpoint=checkpoint)
    except PreWriteRefusal as exc:
        first = exc.reply
        if not isinstance(first,dict):
            raise
        if first.get("error")!=_PLAN:
            # Keep the exact failed event on a clean first-call refusal too.
            # Preserve all other exceptions and never send another command here.
            from .host16_clip_replace import _event_suffix462
            if (first.get("operation")=="replace_audio_clip" and attests_not_submitted(first)
                    and not C.executed(first) and not O.uncertain(first)
                    and first.get("pid",project.pid)==project.pid
                    and first.get("thread",project.thread)==project.thread
                    and first.get("expected_pid",project.pid)==project.pid
                    and first.get("active_root",project.root)==project.root
                    and first.get("project_root",project.root)==project.root
                    and first.get("project_id",project.id)==project.id
                    and _event_suffix462(first.get("failed_event_id"), project.id+".")):
                return first, []
            raise
    if first.get("error")!=_PLAN:
        return first, []
    if not _clean(first,project):
        return dict(first,ok=False,result_unknown=True,do_not_replay=True), []

    from .wav_convert import convert_wav, read_wav_header
    copies=[]
    wire=paths.split(",")
    index=None
    checking=False
    try:
        rate, guard, folder, names, groups = _plan(first, wire)
        from .host16_clip_reuse465 import Conversions
        cache=Conversions(folder,rate,names,groups)
        for index,(src_rate, indices) in groups.items():
            if checkpoint is not None:
                checking=True
                checkpoint()
                checking=False
            src=names[index]
            before=_identity(src)
            copy=cache.lookup(index,src,before)
            reused=copy is not None
            if not reused:
                if read_wav_header(src)["sample_rate"]!=src_rate:
                    raise ValueError("The WAV sample rate changed after preflight.")
                # Preserve the importer's wide PCM/float policy and never overwrite.
                copy=convert_wav(src,folder,rate=rate,wide=True,short_samples=True)
            copies.append(dict(copy,source=src,source_indices=indices,reused=reused))
            if (_identity(src)!=before or copy["from"]["sample_rate"]!=src_rate
                    or copy["to"]["sample_rate"]!=rate):
                raise ValueError("The WAV changed during conversion.")
            copies[-1]["source_file_unchanged"]=True
            cache.keep(index,src,copy,reused)
            encoded=copy["file"].encode("utf-8").hex()
            for pos in indices:
                wire[pos]=encoded
        index=None
        cache.complete()
    except (OSError, ValueError, ImportError, MemoryError, OverflowError, struct.error) as exc:
        if checking:
            raise
        why=str(exc) or type(exc).__name__
        fail=dict(first,error=f"No event replacement submitted. WAV conversion: {why}")
        if index is not None:
            fail["failed_index"]=index
        return fail, copies

    prefix, marker, suffix = command.partition(":paths="+paths+":items=")
    if not marker:
        return dict(first,error="The WAV request changed before submission."), copies
    prepared=f"{prefix}:rate_guard={guard}:paths={','.join(wire)}:items={suffix}"
    # Exactly one call with the new paths. Never fall back to a different rate,
    # create a temporary event, delete output files, or replay a failed command.
    try:
        result=s.call(prepared,writes=True,checkpoint=checkpoint)
    except PreWriteRefusal as exc:
        if not isinstance(exc.reply,dict):
            raise
        result=exc.reply
    return result, copies
