"""Read existing IChordTrackFollower observations on Cubase 16. No chord edit required."""
from __future__ import annotations

from . import host16_outcomes as O, host16_versions as V, transaction
from .host16_context import _bound
from .mailbox import BridgeError

OP = "inspect_track_chord_follower"
MODES = ("off", "chords", "scales", "root_notes", "chords_and_scales", "voicings", "single_voice")
VOICES = ("soprano", "alto", "tenor", "bass")
KINDS = {"MMidiTrackEvent":"midi", "MInstrumentTrackEvent":"instrument", "MAudioTrackEvent":"audio",
         "MSamplerTrackEvent":"sampler", "MDrumTrackEvent":"drum"}


def _classify(f):
    if not isinstance(f, dict) or f.get("interface_verified") is not True or f.get("two_snapshots_equal") is not True:
        return None
    fields = ("parameter_initialized", "parameter_class", "mask_0x4_set", "mode", "voice",
              "mode_in_reference_range", "voice_in_reference_range", "state", "enabled")
    if not all(k in f for k in fields):
        return None
    present, cls, mask, mode, voice, km, kv, state, enabled = (f[k] for k in fields)
    if type(present) is not bool or cls != ("PChordTrackParam" if present else None):
        return None
    unknown = []
    if mask is True:
        if (not present or not all(type(x) is int and -32768<=x<=32767 for x in (mode,voice))
                or km is not (0<=mode<=6) or kv is not (0<=voice<=3)):
            return None
        unknown = [key for key, known in (("mode",km),("voice",kv)) if not known]
        expected = ("unrecognized_mode",None) if not km else ("on",True) if mode else ("off",False)
    else:
        if mask is not (False if present else None) or any(v is not None for v in (mode,voice,km,kv)):
            return None
        expected = ("off",False) if present else ("uninitialized",None)
    if state != expected[0] or enabled is not expected[1]:
        return None
    result = dict(state="unknown_enum" if unknown else state, enabled=enabled, chord_follower=dict(f))
    # Absence of a follow mask on an initialized parameter means off. Keep null storage.
    result.update(stored_mode=mode, stored_voice=voice,
                  mode_name=MODES[mode] if km else ("off" if state == "off" else None),
                  voice_name=VOICES[voice] if kv else None,
                  voice_applies=(mode == 6) if km else (False if state == "off" else None))
    if unknown:
        result["unknown_fields"] = unknown
    return result


def _packet(packet, p, n):
    """A failed item may coexist with other successful per-track observations."""
    if (not isinstance(packet,dict) or not _bound(p,packet) or O.uncertain(packet)
            or packet.get("read_batch") is not True or packet.get("read_only") is not True
            or packet.get("pid")!=p.pid or packet.get("thread")!=p.thread
            or packet.get("host_fault") is not False or packet.get("reply_complete",True) is not True
            or type(packet.get("id")) is not int or packet["id"]<=0
            or any(type(packet.get(k)) is not int or packet[k]!=n for k in ("count","run"))):
        return None
    items = packet.get("items")
    if (not isinstance(items,list) or len(items)!=n
            or any(not isinstance(r,dict) or type(r.get("id")) is not int or r["id"]!=packet["id"] for r in items)
            or type(packet.get("ok_count")) is not int
            or packet["ok_count"]!=sum(r.get("ok") is True for r in items)
            or packet.get("ok") is not (packet["ok_count"]==n)):
        return None
    return items


def _value(p, ref, kind, row):
    if (not isinstance(row,dict) or row.get("ok") is not True or not _bound(p,row) or O.uncertain(row)
            or type(row.get("id")) is not int or row["id"]<=0
            or row.get("same_project_verified") is not True or row.get("operation")!=OP
            or row.get("expected_pid")!=p.pid or row.get("active_root")!=p.root
            or row.get("track_ref")!=ref or row.get("track_kind")!=kind
            or row.get("read_only") is not True or row.get("project_touched") is not False
            or row.get("host_fault") or row.get("submitted") or row.get("executed") or row.get("host_writes")
            or row.get("reply_complete",True) is not True
            or any(type(row.get(k)) is not int or row[k]!=0 for k in ("host_calls_this_request","writes_performed"))):
        return None
    return _classify(row.get("chord_follower"))


def _read(s, pending, checkpoint):
    limit = transaction.MAX_ITEMS if transaction.READ_BATCH and "read_batch" in s.only.enabled else 1
    stop = None
    for offset in range(0,len(pending),limit):
        page = pending[offset:offset+limit]
        if stop is not None:
            for _,_,item in page:
                item["error"] = stop
            continue
        wires = [wire for _,wire,_ in page]
        command = wires[0] if len(page)==1 else transaction.encode_read_batch(wires)
        packet = s.real.call(command, writes=False, checkpoint=checkpoint, defer=False)
        rows = [packet] if len(page)==1 else _packet(packet,s.project,len(page))
        if rows is None:
            # Never retry a rejected packet as independent reads or a transaction.
            reason = packet.get("error") if isinstance(packet,dict) and packet.get("ok") is False else None
            for _,_,item in pending[offset:]:
                item["error"] = reason or "The bridge did not return a complete scoped chord follower batch."
            break
        for (ref,_,item), raw in zip(page,rows,strict=True):
            result = _value(s.project,ref,item["track_kind"],raw)
            if isinstance(raw,dict) and type(raw.get("id")) is int:
                item["request_id"] = str(raw["id"])
            if result is None:
                why = raw.get("error") if isinstance(raw,dict) and raw.get("ok") is False else None
                item["error"] = why or "Track chord follower was not confirmed."
                if (not _bound(s.project,raw) or raw.get("host_fault") or O.uncertain(raw)
                        or why in ("not_available_on_build","unknown_operation","host_busy","project_changed")):
                    stop = why or "Further reads stopped after an invalid project or host state."
            else:
                item.update(result)


def _resolve(studio, s, op, track, tracks, scope, project_id, checkpoint):
    p = s.project
    if project_id is not None and project_id!=p.id:
        raise ValueError("The active project differs from project_id.")
    directory = V._directory(s,checkpoint)
    frame,nodes,_ = directory
    if scope=="all":
        if track is not None or tracks is not None:
            raise ValueError("scope='all' cannot also specify track or tracks.")
        if frame.get("formal_track_traversal_complete") is not True:
            raise BridgeError("Cubase could not identify all project tracks.")
        if any(not isinstance(n.get("native_concrete_class"),str) for n in nodes.values()):
            raise BridgeError("Cubase did not return the project track classes.")
        refs = [r for r,n in nodes.items() if n.get("native_concrete_class") in KINDS]
    else:
        refs = V._targets(studio,p,directory,track,tracks,scope)
        selection = track is None and tracks is None or track=="@selected" or tracks=="@selected"
        if isinstance(tracks,(list,tuple)) and list(tracks)==["@selected"]:
            selection = True
        scope = "selection" if selection else "tracks"
    items, pending = [], []
    for ref in refs:
        node = nodes[ref]
        cls = node.get("native_concrete_class")
        kind = KINDS.get(cls) if isinstance(cls,str) else None
        item = dict(track_id=f"{p.id}.{ref}", track_name=node.get("name"), track_kind=kind,
                    state="unavailable", enabled=None, chord_follower=None)
        items.append(item)
        if not isinstance(cls,str) or (kind and node.get("native_concrete_class_verified") is False):
            item["error"] = "The native track class was not confirmed."
            continue
        if kind is None:
            item.update(state="not_applicable", native_class=cls)
            continue
        try:
            path = V._path(ref,directory)
        except ValueError as e:
            item["error"] = str(e)
            continue
        wire = f"{op}:{p.wire}:track_ref={ref}" + (":parents="+".".join(path[:-1]) if len(path)>1 else "")
        pending.append((ref,wire,item))
    return p,scope,refs,items,pending


def read(studio, s, *, track=None, tracks=None, scope=None, project_id=None, checkpoint=None):
    p,scope,refs,items,pending = _resolve(studio,s,OP,track,tracks,scope,project_id,checkpoint)
    _read(s,pending,checkpoint)
    missing = [row["track_id"] for row in items if row["state"]=="unavailable"]
    return dict(action="read_followers", scope=scope, project_id=p.id, read_only=True,
                status="partial" if missing else "ok", track_ids=V._ids(p,refs), tracks=items,
                unavailable_track_ids=missing)
