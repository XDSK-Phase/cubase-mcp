"""Cubase 16 chord track. The bridge owns the one submitted edit and its history."""
from __future__ import annotations

import math
import re

from pydantic import BaseModel, ConfigDict, Field, StrictInt, model_validator

from ..musical_notation import compact_position, parse_position
from .mailbox import BridgeError
from .music import Position, ProjectSeconds, ProjectTick, resolve_tick

_READ = "inspect_project_chords"
_EDIT = "edit_project_chords"
_CREATE = """Create a Chord Track with tracks_create(tracks=[{"kind":"chord","name":"Chords"}])."""
_REF = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_NOTE = re.compile(r"([A-Ga-g])([#b♯♭]?)")
_ROOTS = {"C":0, "D":2, "E":4, "F":5, "G":7, "A":9, "B":11}
# Intervals above a separate root. Never conflate M7, m7 and 7.
_QUALITY = {
    "":(4,7), "maj":(4,7), "M":(4,7), "min":(3,7), "m":(3,7),
    "5":(7,), "dim":(3,6), "aug":(4,8), "+":(4,8), "sus2":(2,7), "sus4":(5,7),
    "6":(4,7,9), "m6":(3,7,9), "7":(4,7,10), "maj7":(4,7,11), "M7":(4,7,11),
    "m7":(3,7,10), "min7":(3,7,10), "mMaj7":(3,7,11), "mM7":(3,7,11),
    "dim7":(3,6,9), "m7b5":(3,6,10), "ø7":(3,6,10), "7sus4":(5,7,10),
    "add9":(2,4,7), "madd9":(2,3,7), "9":(2,4,7,10), "maj9":(2,4,7,11), "m9":(2,3,7,10),
}


def _note(value):
    if type(value) is int and 0 <= value < 12:
        return value
    match = _NOTE.fullmatch(value.strip()) if isinstance(value, str) else None
    if not match:
        raise ValueError("Use a note name like C#, Bb, or a pitch class 0..11 (C=0).")
    letter, accidental = match.groups()
    return (_ROOTS[letter.upper()] + {"":0, "#":1, "♯":1, "b":-1, "♭":-1}[accidental]) % 12


class ChordSpec(BaseModel):
    model_config = ConfigDict(extra="forbid")
    position: str | Position | ProjectTick | ProjectSeconds
    chord: str | None = Field(default=None, description="Symbol (Am7/G, D/F#, Cmaj7), or give key + structure.")
    key: StrictInt | str | None = Field(default=None, description="Root note or C=0..B=11.")
    bass: StrictInt | str | None = Field(default=None, description="Bass note or 0..11. Defaults to slash bass or root.")
    structure: StrictInt | None = Field(default=None, ge=0, le=2047, description="Bit 0 = +1 semitone, bit 10 = +11.")

    def tones(self):
        key = _note(self.key) if self.key is not None else None
        bass = _note(self.bass) if self.bass is not None else None
        structure = self.structure
        if self.chord is not None:
            symbol, slash, inversion = self.chord.strip().partition("/")
            match = _NOTE.match(symbol)
            quality = symbol[match.end():].strip() if match else None
            if quality not in _QUALITY:
                raise ValueError("Unrecognized chord. Use Am7/G, D/F#, Cmaj7 or explicit key and structure.")
            root = _note(match.group())
            mask = sum(1 << (i-1) for i in _QUALITY[quality])
            if (key is not None and key != root) or (structure is not None and structure != mask):
                raise ValueError("chord conflicts with key or structure.")
            key, structure = root, mask
            if slash:
                low = _note(inversion)
                if bass is not None and bass != low:
                    raise ValueError("The slash note conflicts with bass.")
                bass = low
        if key is None or structure is None:
            raise ValueError("Give chord (e.g. Am7/G) or both key and structure.")
        return key, key if bass is None else bass, structure

    @model_validator(mode="after")
    def valid_tones(self):
        self.tones()
        return self


def _inputs(action, chords, event_ids):
    if action == "edit":
        action = "replace"
    if action not in ("read", "add", "remove", "replace"):
        raise ValueError("Use read, add, remove or replace.")
    if any(x is not None and not isinstance(x, (list,tuple)) for x in (chords, event_ids)):
        raise ValueError("chords and event_ids take lists.")
    if bool(chords) != (action in ("add", "replace")) or bool(event_ids) != (action in ("remove", "replace")):
        raise ValueError("Read without edits. add takes chords, remove takes event_ids, replace takes both.")
    rows = []
    for i, item in enumerate(chords or ()):
        try:
            row = ChordSpec.model_validate(item)
            rows.append((parse_position(row.position, allow_seconds=True), *row.tones()))
        except ValueError as exc:
            raise ValueError(f"chords[{i}]: {exc}") from None
    return action, rows


def _id(project, value, field):
    prefix = project.id + "."
    if not isinstance(value, str) or not value.startswith(prefix) or not _REF.fullmatch(value[len(prefix):]):
        raise ValueError(f"{field} must be a current project ID from chords_edit(action='read').")
    return value[len(prefix):]


def _coordinate_rows(rows, clock):
    grid, tempo, why = clock
    requests = []
    for i, (pos, key, bass, structure) in enumerate(rows):
        try:
            if isinstance(pos, ProjectSeconds):
                seconds = pos.project_seconds
            else:
                if tempo is None:
                    raise ValueError(why.get("seconds") or "No confirmed tempo map. Use project_seconds.")
                seconds = tempo.tick_to_seconds(resolve_tick(pos, grid))
            if not math.isfinite(seconds):
                raise ValueError("Non-finite time.")
        except (ValueError, OverflowError) as exc:
            raise ValueError(f"chords[{i}].position: {exc}") from None
        requests.append((seconds,key,bass,structure))
    return requests


def _ref(key):
    return isinstance(key, str) and _REF.fullmatch(key) is not None


def _seconds(value):
    try:
        return type(value) in (int,float) and math.isfinite(value)
    except OverflowError:
        return False


def _uninterpreted(row):
    fields = []
    if not _seconds(row.get("seconds")):
        fields.append("seconds")
    for key, high in (("key",11), ("bass",11), ("structure",2047)):
        if type(row.get(key)) is not int or not 0 <= row[key] <= high:
            fields.append(key)
    bass = row.get("bass")
    raw = row.get("bass_raw")
    if "bass_raw" in row and (type(raw) is not int or type(bass) is not int or raw not in (bass,bass+24)):
        fields.append("bass_raw")
    return fields


_SPELLINGS445 = ("C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B")
_SUFFIXES445 = {}
for _label445,_tones445 in _QUALITY.items():
    if _label445 not in ("min", "min7"):
        _SUFFIXES445.setdefault(sum(1 << (i-1) for i in _tones445), _label445)


def _label445_of(item):
    root,bass,mask=(item.get(k) for k in ("key","bass","structure"))
    if type(root)!=int or type(bass)!=int or type(mask)!=int or not (0<=root<12 and 0<=bass<12):
        return None
    suffix=_SUFFIXES445.get(mask)
    if suffix is None:
        return None
    return _SPELLINGS445[root]+suffix+("/"+_SPELLINGS445[bass] if bass!=root else "")


def _inventory(project, frame, clock):
    track, rows, count = frame.get("track_ref"), frame.get("items"), frame.get("scale_count")
    if ("track_ref" not in frame or track is not None and not _ref(track)
            or not isinstance(rows, list) or type(count) is not int or count < 0
            or track is None and (rows or count)):
        return None
    present = set()
    items = []
    for row in rows:
        key = row.get("event_ref") if isinstance(row, dict) else None
        if not _ref(key) or key in present or key == track:
            return None
        seconds = row.get("seconds")
        present.add(key)
        fid = f"{project.id}.{key}"
        item = {**row, "id":fid}
        # An empty chord or an unknown bass representation still has an identity.
        # Report the original values, never silently turn one into a triad.
        unknown = _uninterpreted(row)
        if unknown:
            item["uninterpreted_fields"] = unknown
        if not set(unknown).intersection(("key","bass","bass_raw","structure")):
            symbol=_label445_of(item)
            if symbol is not None:
                item["chord"]=symbol
        if "seconds" not in unknown:
            item["project_seconds"] = seconds
        if clock[1] is not None and "seconds" not in unknown:
            try:
                at = compact_position(clock[0], clock[1], seconds=seconds)
            except (ArithmeticError, ValueError):
                at = None
            if at:
                item["at"] = at
        items.append(item)
    return {"track_id":f"{project.id}.{track}" if track else None, "items":items, "scale_count":count,
            "chord_count":len(items), "event_ids":[item["id"] for item in items]}, present


def _inspect(s, project, checkpoint):
    from .host16_context import _bound
    s.ladder.ensure(5)
    frame = s.real.call(f"{_READ}:{project.wire}", writes=False, checkpoint=checkpoint, defer=False)
    if not isinstance(frame, dict):
        raise BridgeError("No chord track reply.")
    if frame.get("ok") is not True or not _scope(project, frame) or not _bound(project, frame):
        raise BridgeError(f"Cannot read chords in this project: {frame.get('error') or 'project changed'}.",
                          request_id=frame.get("id"))
    return frame


def _scope(project, frame):
    return frame.get("expected_pid") == project.pid and frame.get("active_root") == project.root


def _differences(rows, added_refs, items):
    # Native added_refs retain request order; the returned inventory is in timeline order.
    by_ref = {item["event_ref"]:item for item in items}
    for i, (ref, requested) in enumerate(zip(added_refs,rows)):
        row = by_ref[ref]
        want = dict(zip(("seconds", "key", "bass", "structure"), requested))
        unknown = row.get("uninterpreted_fields", ())
        changed = {k:v for k,v in want.items() if k in unknown or row.get(k) != v}
        if "bass_raw" in unknown:
            changed["bass"] = want["bass"]
        if changed:
            diff = dict(index=i, event_id=row["id"], requested=changed, observed={k:row.get(k) for k in changed})
            if "bass" in changed and "bass_raw" in row:
                diff["observed"]["bass_raw"] = row["bass_raw"]
            if "seconds" in changed and "seconds" not in unknown:
                diff["delta_seconds"] = row["seconds"] - want["seconds"]
            yield diff


def _receipt(project, action, track, removed, rows, frame, clock, turn):
    from . import host16_outcomes as O
    from .host16_contract import executed
    from .host16_context import _bound
    if not isinstance(frame, dict):
        frame = {"error":"No chord edit receipt."}
    answer = {"action":action, "project_id":project.id, "track_id":f"{project.id}.{track}"}
    if (frame.get("ok") is False and frame.get("submitted") is False and not executed(frame)
            and not O.uncertain(frame)):
        return dict(answer, status="incomplete", outcome="not_submitted", submitted=False,
                    request_id=str(frame["id"]) if frame.get("id") is not None else None,
                    error=frame.get("error") or "Chord edit not submitted.", native_reply=frame)
    turn.mutated = True
    bound = _scope(project, frame) and _bound(project, frame) and frame.get("track_ref") == track
    view = _inventory(project, frame, clock) if bound else None
    if view:
        answer.update(view[0])
    for field in ("history_ownership", "independent_readback"):
        if type(frame.get(field)) is bool:
            answer[field] = frame[field]
    ids = {}
    for field, size in (("added",len(rows)), ("removed",len(removed))):
        refs = frame.get(field + "_refs")
        if bound and isinstance(refs, list) and all(_ref(r) for r in refs):
            if len(set(refs)) == len(refs) == size:
                ids[field] = refs
                answer[field + "_ids"] = [f"{project.id}.{r}" for r in refs]
    if (frame.get("ok") is not True or frame.get("submitted") is not True or O.uncertain(frame)
            or frame.get("independent_readback") is not True or not view or len(ids) != 2
            or set(removed) != set(ids["removed"]) or set(removed) & view[1]
            or not set(ids["added"]) <= view[1]):
        turn.hold(_EDIT, frame)
        return answer
    answer.update(status="applied", submitted=True, request_id=str(frame["id"]) if frame.get("id") is not None else None)
    if rows:
        differences = list(_differences(rows, ids["added"], answer["items"]))
        answer["requested_values_matched"] = not differences
        if differences:
            answer["value_differences"] = differences
    if frame.get("history_ownership") is True:
        answer["undo"] = {"tool":"undo_edit", "args":{"scope":"project_undo"}}
    return answer


def edit(s, action, *, chords=None, event_ids=None, track=None, project_id=None, checkpoint=None):
    from . import host16_project as P
    if P.features(s.only).get("chord_edit_v1") is not True:
        raise BridgeError("This Cubase 16 bridge does not advertise chord editing. No chord command sent.")
    action, rows = _inputs(action, chords, event_ids)
    project = s.project
    if project_id is not None and project_id != project.id:
        raise ValueError("The active project differs from project_id.")
    target = _id(project, track, "track") if track is not None else None
    removed = [_id(project, value, f"event_ids[{i}]") for i, value in enumerate(event_ids or ())]
    if len(set(removed)) != len(removed):
        raise ValueError("The same chord event was listed twice.")
    clock = (None, None, {})
    if action == "read" or target is None:
        frame = _inspect(s, project, checkpoint)
        if target is not None and frame.get("track_ref") != target:
            raise ValueError("The chord track does not match track.")
        target = frame.get("track_ref")
        if action == "read" and frame.get("items"):
            clock = s.time_base()
        view = _inventory(project, frame, clock)
        if view is None:
            raise BridgeError("Incomplete chord inventory.", request_id=frame.get("id"))
        if action == "read":
            result = dict(view[0], action=action, status="ok", project_id=project.id,
                          request_id=str(frame["id"]) if frame.get("id") is not None else None)
            if target is None:
                result["next"] = _CREATE
            return result
        if target is None:
            raise ValueError("No Chord Track. " + _CREATE)
        if not set(removed) <= view[1]:
            raise ValueError("An event ID does not belong to this chord track. Read current chord IDs.")
    if any(not isinstance(r[0], ProjectSeconds) for r in rows):
        clock = s.time_base()
    requests = _coordinate_rows(rows, clock)
    additions = ";".join(f"{secs:.17g},{k},{b},{st}" for secs,k,b,st in requests) or "-"
    wire = (f"{_EDIT}:{project.wire}:track_ref={target}:remove={','.join(removed) or '-'}"
            f":add={additions}")
    s.turn.check_write()
    s.ladder.ensure(12)
    try:
        reply = s.real.call(wire, writes=True, checkpoint=checkpoint, defer=False)
    except BridgeError as exc:
        if exc.outcome != "not_submitted":
            s.turn.mutated = True
        raise
    # Never ask Cubase to repeat a submitted edit, even after an incomplete readback.
    return _receipt(project, action, target, removed, requests, reply, clock, s.turn)
