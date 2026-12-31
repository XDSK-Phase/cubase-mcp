"""One request for a MIDI Project frame when the bridge supplies the selection bits.

Use the host 15 project/history checks. The 16 envelope additionally binds the
inner replies to their native request, target process and selected project.
Nothing here authorizes a write, caches a partial tree or simulates a history
bracket on an older bridge.
"""
from __future__ import annotations

from . import host, host16_project as P, host16_reads as R, transaction
from .host16_audio_edit import TOOLS as AUDIO_TOOLS
from .mailbox import BridgeError


def _shape(session, project, ops):
    enabled = session.only.enabled
    if (not transaction.READ_BATCH or "read_batch" not in enabled
            or session.turn.tool in AUDIO_TOOLS or session.turn.tool in ("track_organize", "project_select")
            or R.TREE not in enabled or R.GRID not in enabled
            or P.features(session.only).get("project_row_frame_v1") is not True
            or not P.available(session.only, "history_tops", P.TOPS)):
        return False
    # Only the ordinary full frame. No aliases for pages, stack audit, an audio
    # snapshot, a command at a different root, or a request with extra options.
    return (len(ops) == 2 and ops[1] == R.GRID and ops[0] in (
        f"{R.SELECTION}:{project.wire}", f"inspect_project_track_rows:{project.wire}"))


def _missing(session, reply):
    session._part_selection_frame = None
    host._observe_project(session, None)
    raise BridgeError("Cubase 16 could not return one complete, stable track and time-grid frame for this project.",
                      request_id=reply.get("id") if isinstance(reply, dict) else None,
                      outcome="not_submitted")


def _scope(session, project, command):
    """A translated request must not quietly follow a different active project."""
    fields = command.split(":")[1:]
    for key, expected in (("expected_pid", str(project.pid)), ("expected_root", project.root)):
        values = [s.partition("=")[2] for s in fields if s.partition("=")[0] == key]
        if key == "expected_root":
            values = [v.lower().removeprefix("0x") for v in values]
        if values and values != [expected]:
            _missing(session, None)


def _bound(project, row):
    """Older wire replies omit some identity words. A present conflict is never omitted."""
    return (isinstance(row, dict) and R._clock_matches(row, project)
        and all(k not in row or type(row[k]) is int and row[k] == expected
                for k, expected in (("pid", project.pid), ("thread", project.thread), ("expected_pid", project.pid)))
        and all(k not in row or isinstance(row[k], str) and row[k].lower().removeprefix("0x") == project.root
                for k in ("active_root", "expected_root", "active_project_root"))
        and row.get("active_root_unchanged", True) is True)


def _same_source(project, row):
    """Inventory can come from an older service without a build or active-root member."""
    bid = getattr(project, "build_id", None)
    return _bound(project, row) and (not bid or row.get("build_id", bid) == bid)


def _selection(session, project, snap):
    picked, unknown = snap.get("selected_track_refs"), snap.get("unknown_selection_track_refs")
    if (not _bound(project, snap) or snap.get("track_selection_from_snapshot") is not True
            or type(snap.get("selected_set_complete")) is not bool
            or type(snap.get("formal_track_traversal_complete")) is not bool
            or not isinstance(picked, list) or not isinstance(unknown, list)
            or not all(isinstance(x, str) and x for x in (*picked, *unknown))
            or len(set(picked + unknown)) != len(picked) + len(unknown)
            or (snap["selected_set_complete"] and (unknown or not snap["formal_track_traversal_complete"]))):
        _missing(session, snap)
    if picked:
        refs = {n.get("event_ref") for n in snap["nodes"] if isinstance(n, dict)
                and n.get("formal_track_compatible") is True and isinstance(n.get("event_ref"), str)}
        if any(r not in refs for r in picked):
            _missing(session, snap)


def row_tree(session):
    """Tick/seconds and other non-score positions don't need a second grid observation."""
    if (session.turn.tool in ("part_create", "part_duplicate", "midi_compose", "midi_add_notes")
            and R.TREE in session.only.enabled and P.features(session.only).get("project_row_frame_v1") is True):
        project = session.project
        answer = session.real.call(f"{R.TREE}:{project.wire}:with_selection=1", defer=False)
        snap = R.checked_tree(answer, project, session.only)
        _selection(session, project, snap)
        return snap
    return session.tree()


def verify_row_scope(session, command):
    _scope(session, session.project, command)


def _single(session, project, ops):
    top = f"{P.TOPS}:{project.wire}"
    tree = f"{R.TREE}:{project.wire}:with_selection=1"
    # A scored creation already needs both conversions. Ask for them against
    # one project, selection and history in the same request. Keep the normal
    # two-result interface of the Cubase 15 resolver.
    timed = (session.turn.tool in ("part_create", "midi_compose") and R.TEMPO in session.only.enabled)
    inner = (tree, R.GRID, R.TEMPO) if timed else (tree, R.GRID)
    # Only an explicitly supplied channel ID needs the reverse join. On the
    # normal scored path this is one more content-free read in the same frame.
    joined336 = False
    if getattr(session.turn,"part_channel336",None):
        from .host16_part_create import channel336
        command336 = f"{R.JOIN}:{project.wire}:all_tracks=1"
        if channel336(session) and R.JOIN in session.only.enabled and transaction.read_batchable(command336):
            inner = (*inner, command336)
            joined336 = True
    wires = [top, *inner, top]
    # All are read-only, level-0 commands. Avoid the compatibility
    # dispatcher which can reissue an unavailable row in a later request.
    reply = session.real.call(transaction.encode_read_batch(wires), defer=False)
    rows = reply.get("items") if isinstance(reply, dict) else None
    if (not isinstance(rows, list) or len(rows) != len(wires) or not all(isinstance(r, dict) for r in rows)
            or reply.get("read_batch") is not True or reply.get("read_only") is not True
            or reply.get("host_fault") is True or reply.get("ok") is not True
            or reply.get("pid") != project.pid or reply.get("thread") != project.thread or not _bound(project, reply)
            or type(reply.get("id")) is not int or reply["id"] <= 0
            or any(reply.get(k) != len(wires) for k in ("count", "run", "ok_count"))
            or any(r.get("id") != reply["id"] or not R._ok_reply(r, project) or not _bound(project, r) or r.get("read_only") is not True
                   or (r.get("host_writes",0) != 0 or r.get("host_calls_this_request") != 0
                       if joined336 and r is rows[-2] else r.get("host_writes") != 0) for r in rows)):
        _missing(session, reply)
    for edge in (rows[0], rows[-1]):
        if (any(k not in edge or edge[k] is None for k in host._TOPS_KEYS)
                or str(edge.get("active_root")).lower().removeprefix("0x") != project.root):
            _missing(session, reply)
    snap, grid, *clock = host._verified_project_reads(session, project, inner, reply, publish=False)
    R.checked_tree(snap, project, session.only)
    _selection(session, project, snap)
    if grid.get("operation") != R.GRID:
        _missing(session, reply)
    if joined336:
        from .host16_part_create import rows as part_rows
        # runItem16 supplies the common request ID. The map reports its own
        # expected_pid and active_root, while pid/thread belong to read_batch.
        # Match host._verified_project_reads' published view, locally and only
        # after all item, project and history guards. Never replace a child field.
        join = {"pid": reply["pid"], "thread": reply["thread"], **clock.pop()}
        tracks = part_rows(session, snap, join336=join)
    else:
        tracks = session._rows_of(snap)
    session._last_id = reply["id"]
    if timed:
        # Native tempo_map keeps the 15 success shape (no operation key).
        # The ordered frame contains the tempo replica, never another grid.
        if len(clock) != 1 or clock[0].get("operation", R.TEMPO) != R.TEMPO:
            _missing(session, reply)
        replica = clock[0].get("replica")
        if not isinstance(replica, dict) or not isinstance(replica.get("tempo"), dict):
            _missing(session, reply)
        a, b = (r.get("timebase_scope") or {} for r in (grid, clock[0]))
        if a and b and a.get("scope_epoch") != b.get("scope_epoch"):
            _missing(session, reply)
        session.pin_coordinate_frame(project, grid, clock[0])
    return [tracks, grid], reply


def read(session, project, operations):
    session._coordinate_frame = None
    session._part_selection_frame = None
    session.flush()
    if session.project.id != project.id:
        _missing(session, None)
    for op in operations:
        if op.partition(":")[0] in (R.SELECTION, "inspect_project_track_rows", R.TREE, R.GRID):
            _scope(session, project, op)
    if _shape(session, project, operations):
        return _single(session, project, operations)
    # This also preserves individually translated reads (audio, lanes,
    # smaller clients, and option-bearing requests). No fabricated history
    # proof or inner JSON serialization for native Python callers.
    try:
        results = []
        for op in operations:
            row = session.call(op, defer=False)
            if not isinstance(row, dict) or row.get("ok") is not True:
                detail = row.get("error") if isinstance(row, dict) else None
                raise BridgeError(f"{op.partition(':')[0]}: {detail or 'native read refused'}.")
            if op.partition(":")[0] in (R.SELECTION, "inspect_project_track_rows", R.TREE, R.GRID) and not _bound(project, row):
                _missing(session, row)
            results.append(row)
        return results, None
    except BaseException:
        # A second read (especially the time grid on pre-v1 bridges) may
        # have invalidated the first. It is never a reusable selection.
        session._part_selection_frame = None
        raise
