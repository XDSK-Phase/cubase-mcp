"""part_create on Cubase 16: the Cubase 15 tool code, on the 16 session.

The bridge says in read_chain.project_features.part_create that it serves the creation. Without that word (an older bridge)
the call keeps today's refusal."""
from __future__ import annotations


def available(only, name, args, kwargs):
    chain = (getattr(only, "status", None) or {}).get("read_chain")
    features = chain.get("project_features") if isinstance(chain, dict) else None
    return isinstance(features, dict) and features.get("part_create") is True


def route(name, studio, only, args, kwargs):
    from ..facade16 import _plain, _run
    from . import host16_reads as R
    target = kwargs.get("track")
    channel = target if isinstance(target, str) and R._MIXER_ID.fullmatch(target.lower()) else None
    return _run(studio, only, "part_create", lambda view: _plain(view.part_create)(view, *args, **kwargs),
                part_channel336=channel)


def channel336(session):
    """No lookup for a track ID, name or current selection. No '-1' alias for a mixer ID."""
    from . import host16_reads as R
    from .mailbox import BridgeError
    turn = getattr(session, "turn", None)
    target = getattr(turn, "part_channel336", None) if getattr(turn, "tool", None) == "part_create" else None
    if not target:
        return None
    project = session.project
    if not target.lower().startswith(project.id + "."):
        raise BridgeError("This mixer channel belongs to another project. Refresh plugins_read_slots.",
                          outcome="not_submitted")
    if not R._has_map(project,session.only):
        raise BridgeError("This is a mixer channel ID. Use the track ID from project_overview or "
                          "a unique MIDI or instrument track name on this bridge.", outcome="not_submitted")
    return target


def bind336(session, tree, target, join):
    from . import host16_reads as R
    from .mailbox import BridgeError
    project = session.project
    prefix = project.id + "."
    native = target[len(prefix):].lower()
    tracks = R._tracks(tree)
    mapping = (R._join_map(session.real, project, session.only, tracks) if join is None
               else R._checked_map336(join, project, session.only, tracks))
    try:
        ref = R._mapped_ref(mapping, native) if mapping is not None else None
    except BridgeError as exc:
        raise BridgeError(f"Cannot identify one Part track for {target!r} ({exc}). "
                          "Use its track ID from project_overview.", outcome="not_submitted") from exc
    if not ref or ref not in tracks:
        raise BridgeError(f"No unique project track for mixer channel {target!r}. "
                          "Pass a track ID from project_overview or a unique MIDI or instrument track name.",
                          outcome="not_submitted")
    return target, prefix + ref


def _compatible_selection(tree, reply):
    """No second walk when the selection is part of the first native result.
    Only compare the selected members of a legacy split response. Point and
    Part content is still taken from the full tree.
    """
    ids = reply.get("selected_track_refs")
    if not isinstance(ids, list) or not all(isinstance(s, str) and s for s in ids) or len(set(ids)) != len(ids):
        return False
    if tree is reply:
        return True
    chosen = set(ids)
    if "tracks" in reply:
        detail = reply.get("tracks")
        if not isinstance(detail, list):
            return False
        for row in detail:
            if (not isinstance(row, dict) or row.get("selection_known") is False or
                    type(row.get("selected")) is bool and row["selected"] != (row.get("track_ref") in chosen)):
                return False
    if not chosen or "tree" not in reply:
        return True
    if not isinstance(reply["tree"], list):
        return False
    def group(nodes):
        return [n for n in nodes if isinstance(n, dict) and isinstance(n.get("event_ref"), str)
                and n["event_ref"] in chosen]
    a, b = group(tree["nodes"]), group(reply["tree"])
    if len(a) != len(chosen) or len(a) != len(b):
        return False
    second = {r["event_ref"]: r for r in b}
    if set(second) != chosen or {r["event_ref"] for r in a} != chosen:
        return False
    return all(r.get(key) == second[r["event_ref"]][key] for r in a
               for key in ("native_primary_ref", "event_path", "parent_event_ref", "formal_track_compatible")
               if key in second[r["event_ref"]] and key in r)


def rows(session16, tree, *, join336=None):
    """Prefer selection from the exact track snapshot; older builds return it through a separate read."""
    from .host16_reads import SELECTION, _ok_reply
    reply = (tree if tree.get("track_selection_from_snapshot") is True else
             session16.real.call(f"{SELECTION}:{session16.project.wire}"))
    from .host16_context import _bound, _missing
    if not _bound(session16.project, reply) or reply.get("two_track_snapshots_stable", True) is not True:
        _missing(session16, reply)
    # Unknown selection on an automation row is unrelated to the identity
    # of an explicitly addressed MIDI track. Keep the two proofs separate.
    ok = _ok_reply(reply, session16.project)
    formal = (ok or (reply.get("error") == "some_track_selection_unknown"
                     and reply.get("two_track_snapshots_stable") is True
                     and reply.get("active_root_unchanged") is True
                     and reply.get("active_root") == session16.project.root
                     and reply.get("expected_pid") == session16.project.pid))
    good = ok and not reply.get("unknown_selection_track_refs") and _compatible_selection(tree, reply)
    target = channel336(session16)
    # A private tuple ties this call's original selection to its exact event ID.
    # The regular 15 selector still checks track family; _target checks concrete
    # class, path, current project, duplicates and the original capture.
    bound = {"_part_target336":bind336(session16,tree,target,join336)} if target else {}
    return {**tree, **bound, "tree": tree["nodes"],
            "formal_track_traversal_complete": formal and reply.get("formal_track_traversal_complete") is True,
            "selected_track_refs": reply.get("selected_track_refs") if good else None,
            "selected_set_complete": good and reply.get("selected_set_complete") is True}
