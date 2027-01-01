"""Explicit RC8 track/part_at selectors on the ordinary Cubase 16 MIDI path.
No persistent selection cache. The reference selected on a write still goes
through _Edit, including the shared-target and history checks.
"""
from __future__ import annotations
from dataclasses import dataclass
from math import isfinite

from . import batch_scope, host16_reads as R, midi_program as program
from .host16_part_tools import _scoped_catalog, _reject, _bind_projected309


@dataclass(frozen=True)
class Query:
    part: str | None
    track: str | None
    at: object = None
    first: tuple = ()
    fill_gap: bool = False


class PointGap483(Exception):
    """Only emitted for a confirmed first-point miss, before the MIDI write."""
    def __init__(self, target):
        self.target = target


def route(name, args, kwargs):
    """Normalize extra public selectors only after the host is known to be 16."""
    if name not in {"midi_add_notes", "midi_edit_notes", "midi_delete_events", "midi_add_controls",
                    "midi_edit_controls", "midi_add_lane_points", "midi_edit_lane_points"}:
        return kwargs
    opts = dict(kwargs)
    part, track, at = opts.get("part"), opts.pop("track", None), opts.pop("part_at", None)
    if name == "midi_add_notes" and part is None and at is None and track is not None:
        # Keep the existing track-only placement and auto-create route.
        opts["track"] = track
    elif track is not None or at is not None:
        first = ()
        if part is None and at is None and name in ("midi_add_controls", "midi_add_lane_points"):
            points = args[0] if args else opts.get("controls" if name == "midi_add_controls" else "points")
            if not points:
                raise ValueError("Provide at least one MIDI point.")
            first = tuple(p.position if hasattr(p,"position") else p["position"] for p in points)
        opts["part"] = Query(part, track, at, first, bool(first) and opts.get("replace") is None)
    return opts


def _parts(project, tree, q):
    _, candidates = _scoped_catalog(tree, project, q.track)
    if q.part is None:
        return candidates
    if not isinstance(q.part, str) or not q.part:
        raise ValueError("Specify a MIDI Part name or its current ID.")
    if R.scoped_id(q.part):
        refs = [ref for ref in candidates if f"{project.id}.{ref}" == q.part.lower()]
    else:
        wanted = q.part.casefold()
        refs = [ref for ref, row in candidates.items() if (R._name(row) or "").casefold() == wanted]
        # A missing / partial label on another Part matters only when it
        # can also cover this position. Filter by time before case preference.
        for key, node in candidates.items():
            if node.get("name_truncated") or node.get("name_complete") is False:
                if key not in refs and (not isinstance(node.get("name"), str) or wanted.startswith(node["name"].casefold())):
                    refs.append(key)
    if not refs:
        _reject("No MIDI Part matches this Part and track in the current project.")
    return {key: candidates[key] for key in refs}


def _covers(entry, tick):
    bounds = R._bounds(entry) if entry.get("ok") is True else None
    if not bounds or not all(isfinite(v) for v in bounds.values()):
        _reject("The MIDI Part bounds could not be read.")
    return bounds["project_start_tick"] <= tick < bounds["project_end_tick"]


def _name_matches(matches, candidates, q):
    if q.part is None or R.scoped_id(q.part):
        return matches
    exact = {k:v for k,v in matches.items() if R._name(candidates[k]) == q.part}
    for key in matches:
        n = candidates[key]
        if n.get("name_truncated") or n.get("name_complete") is False:
            if not exact or not isinstance(n.get("name"),str) or q.part.startswith(n["name"]):
                _reject("The matching MIDI Part label was incomplete.")
    return exact or matches


def _described(session, only, project, candidates, matches):
    """Name, ID and range of each match, as 15 lists them. The ambiguity stands even if the ranges cannot be read."""
    from .mailbox import BridgeError
    entries = {k: v for k, v in matches.items() if isinstance(v, dict)}
    unread = [k for k in matches if k not in entries]
    if unread:
        try:
            if R.has_bounds_only(only) and all(candidates[k].get("event_path") for k in unread):
                paths = [".".join(map(str, candidates[k]["event_path"])) for k in unread]
                frame = R.read_bounds_only(session, only, project, unread, paths)
            else:
                frame = R.read_parts(session, unread, only, ":from=t:0:to=t:1")
            entries.update((e["part_id"], e) for e in frame["parts"])
        except (BridgeError, ValueError, KeyError, TypeError):
            pass
    for key in matches:
        b = R._bounds(entries.get(key) or {}) or {}
        yield (f"{R._name(candidates[key])!r} (id={project.id}.{key}, start_tick={b.get('project_start_tick')}, "
               f"end_tick={b.get('project_end_tick')})")


def _identify(session, only, candidates, when, project, q, *, native_score=False, marked298=False, score_siblings303=False, edit=False, fill_gap=False):
    refs = list(candidates)
    if len(refs) == 1:
        # The edit/read already fetches this Part. Verify its bounds there.
        _name_matches({refs[0]:None}, candidates, q)
        return refs[0], None
    matches = {}
    # A one-tick filter trims only the reply. It still walks every event
    # of unrelated Parts, including score rows outside this operation.
    compact = (when is not None and R.has_bounds_only(only) and
               (marked298 or all(candidates[k].get("event_path") for k in refs)))
    if when is None:
        matches = dict.fromkeys(refs)
    else:
        suffix = ""
        chain = (getattr(only, "status", None) or {}).get("read_chain") or {}
        if native_score and (chain.get("midi_features") or {}).get("lyrics") is not True:
            suffix = ":lyrics=audit"
        if score_siblings303 and not native_score and not marked298:
            suffix += ":score_siblings=1"
        # One native directory per page. 256 bounds IDs fit in 4.4 kB even at 16 hex digits.
        # Limit linear lookups and deep-path replies per call, never the total candidates.
        page_size = 256 if compact else R.REQUEST_PARTS
        for begin in range(0, len(refs), page_size):
            batch = refs[begin:begin + page_size]
            if compact:
                paths = [".".join(map(str, candidates[key].get("event_path") or [])) for key in batch]
                frame = R.read_bounds_only(session, only, project, batch, paths)
            else:
                frame = R.read_parts(session, batch, only, ":from=t:0:to=t:1" + suffix)
            if fill_gap and [r.get("part_id") for r in frame["parts"]] != batch:
                _reject("Incomplete or changed MIDI Part bounds.")
            for entry in frame["parts"]:
                if _covers(entry, when):
                    matches[entry["part_id"]] = entry
    matches = _name_matches(matches, candidates, q)
    if not matches:
        if fill_gap:
            return None, None
        _reject("No existing MIDI Part covers part_at. The end is exclusive.")
    if len(matches) != 1:
        if marked298 and when is None:
            # An ambiguous name does not warrant a payload walk for each candidate.
            names = ", ".join(f"{R._name(candidates[k])!r} (id={project.id}.{k})" for k in list(matches)[:8])
        else:
            names = ", ".join(_described(session, only, project, candidates, dict(list(matches.items())[:8])))
        raise ValueError(f"{len(matches)} MIDI Parts match this track and position. "
                         f"Specify part (its ID) or part_at. Candidates: {names}.")
    ref, entry = next(iter(matches.items()))
    if compact and edit:
        # A projection has no content token. Keep the first normal token
        # (including score siblings), then _Edit's independent full read
        # and Target.verify as before. Do not bind an adjacent Part.
        entry = _bind_projected309(session, only, entry, suffix)
        if not _covers(entry, when):
            _reject("The MIDI Part no longer covers the requested position.")
    return ref, entry


class Target:
    def __init__(self, session, only, q, scope, *, edit=False, native_score=False, selected_read302=False, score_siblings303=False):
        if scope == "editor_selection":
            features = (only.status.get("read_chain") or {}).get("midi_features") or {}
            if features.get("editor_selection") is not True:
                _reject("The Key Editor selection is unavailable on this build.")
        self.query = q
        self.project = project = R.observe_project(session, only)
        self.tree = R.read_tree(session, project, only)
        marked298 = not edit and scope == "part_selection"
        self.verify_marked298 = marked298 and q.part == "@selected"
        # A track/position qualifies the selected Part. A different Part with
        # the literal name "@selected" must never replace that target.
        selected302 = selected_read302 and not edit and scope == "part" and q.part == "@selected"
        self.fill_gap = False
        if edit and q.fill_gap:
            from .host16_part_create import available
            self.fill_gap = (available(only, "part_create", (), {}) and
                             only.status["read_chain"]["midi_features"].get("expected_part") is True)
        if self.fill_gap:
            self.session, self.only = session, only
            self.owner, self.candidates = _scoped_catalog(self.tree, project, q.track, allow_empty=True)
        elif selected302:
            # Resolve globally before track/time qualification. A second selected
            # Part outside the requested track must not be silently ignored.
            _, parts = R._midi_parts(self.tree, project)
            observed = R._selection_from_tree(self.tree, parts)
            if observed is None:
                node = R.selected_part(session, project, parts) if parts and R.SELECTED in only.enabled else None
            else:
                node = observed[0] if len(observed) == 1 else None
            if node is None or sum(p["event_ref"] == node["event_ref"] for p in parts) != 1:
                _reject("Select exactly one MIDI Part in the Project window for part='@selected'. "
                        "Use scope='part_selection' for just the marked events within one Part.")
            ref = node["event_ref"]
            if q.track is not None and ref not in _scoped_catalog(self.tree, project, q.track)[1]:
                _reject("The selected MIDI Part is not on the requested track.")
            self.candidates = {ref: node}
        else:
            self.candidates = _parts(project, self.tree, Query(None,q.track,q.at) if self.verify_marked298 else q)
        self.grid, self.tempo, self.why = R.time_base(session, project, only)
        self.when = None
        if q.at is not None or q.first:
            axis = program.TimeAxis(self.grid, self.tempo)
            self.when = (program.tick(q.at, axis) if q.at is not None else
                         min(program.tick(value, axis) for value in q.first))
        if self.verify_marked298:
            self.ref = self.initial = self.node = None
            return
        if selected302:
            # As for an explicit ID, check part_at on the one event read.
            self.ref, self.initial = ref, None
        elif marked298:
            self.ref, self.initial = _identify(session, only, self.candidates, self.when, project, q,
                                               native_score=native_score, marked298=True)
        else:
            self.ref, self.initial = _identify(session, only, self.candidates, self.when, project, q,
                                               native_score=native_score, score_siblings303=edit and score_siblings303,
                                               edit=edit, fill_gap=self.fill_gap)
            if self.ref is None and self.fill_gap:
                raise PointGap483(self)
        self.node = self.candidates[self.ref]
        if edit and q.part:
            from .host import Part
            from .cooperation import verify_part
            verify_part(project, [Part(self.node, project)], q.part)

    @property
    def bound(self):
        return self.project, self.ref, self.node, self.grid, self.tempo, self.why

    def verify(self, entry, edit=None):
        if entry.get("part_id") != self.ref:
            _reject("The MIDI target changed while resolving part_at.")
        if self.when is not None and not _covers(entry, self.when):
            if self.initial is not None:
                _reject("The MIDI Part no longer covers the requested position.")
            if self.fill_gap:
                raise PointGap483(self)
            # A single match is read once. Nothing established it ever covered
            # this position, so its current bounds are more useful than a retry.
            b = R._bounds(entry)
            _reject(f"The requested tick {self.when} is outside this MIDI Part "
                    f"[{b['project_start_tick']}, {b['project_end_tick']}). The end is exclusive.")
        if edit is None:
            return
        from .host16_follow import token, _valid
        if not edit.expected_part:
            _reject("This bridge did not return the MIDI Part binding for the requested edit.")
        if self.initial is not None and self.initial.get("expected_part") != edit.expected_part:
            owner = token(edit)
            content = self.initial.get("shared_content_token")
            if not (owner and (owner == self.initial.get("expected_target") or
                               _valid(content) and content == entry.get("shared_content_token"))):
                _reject("The selected MIDI Part changed between the two reads.")
            edit._follow_seen = True
        # A Part can move to another track between the directory and its
        # first event capture. After this fence the native target token owns it.
        with batch_scope.fresh_reads():
            tree = R.read_tree(edit.session, self.project, edit.only)
            current = _parts(self.project, tree, self.query)
            if self.ref not in current or current[self.ref]["parent_event_ref"] != self.node["parent_event_ref"]:
                _reject("The MIDI Part changed tracks before submission.")
            if (current.keys() != self.candidates.keys()
                    or self.query.part is not None and not R.scoped_id(self.query.part)
                    and any(R._name(row) != R._name(self.candidates[key]) for key,row in current.items())):
                now, _ = _identify(edit.session, edit.only, current, self.when, self.project, self.query)
                if now != self.ref:
                    _reject("A different MIDI Part now covers part_at.")


def read_target(session, only, part, scope, track, part_at, *, native_score=False):
    selected302 = scope == "part" and part == "@selected"
    if not selected302 and track is None and part_at is None:
        project, ref, node, tree = R._target(session, only, part, scope)
        return project, ref, node, tree, R.time_base(session, project, only), None
    with batch_scope.fresh_reads():
        target = Target(session, only, Query(part, track, part_at), scope, native_score=native_score,
                        selected_read302=selected302)
    return (target.project, target.ref, target.node, target.tree,
            (target.grid, target.tempo, target.why), target)


def scoped(target, session, only, project, ref, node, tree, scope, extra):
    if target is None:
        return R.scoped_events(session, only, project, ref, node, tree, scope, extra)
    with batch_scope.fresh_reads():
        owner310 = (target.query.track is not None and scope != "part_selection"
                    and ((only.status.get("read_chain") or {}).get("midi_features") or {}).get("part_owner_v1") is True)
        if owner310:
            extra += ":part_owner=1"
        frame = R.scoped_events(session, only, project, ref, node, tree, scope, extra)
        if scope == "part_selection" and target.verify_marked298:
            resolved = frame[0]
            if resolved not in target.candidates:
                _reject("The selected MIDI Part is not on the requested track.")
            target.ref, target.node = resolved, target.candidates[resolved]
            frame = (resolved, target.node, *frame[2:])
        if target.query.track is not None and (owner310 or scope == "part_selection" or "part_owner_at_read" in frame[3]):
            # A track-qualified read cannot silently change tracks while rows
            # are being captured. Older bridges may omit this evidence on
            # ordinary reads. An unqualified ID still follows its real owner.
            owner = frame[3].get("part_owner_at_read")
            if (not isinstance(owner,dict) or not owner.get("track_ref")
                    or owner["track_ref"] != target.node.get("parent_event_ref")):
                _reject("The marked MIDI Part's track changed or could not be verified at read time."
                        if scope == "part_selection" else
                        "The MIDI Part's track changed or could not be verified at read time.")
        target.verify(frame[3])
    return frame
