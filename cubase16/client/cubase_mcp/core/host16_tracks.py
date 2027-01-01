"""P6. Existing track commands only. The configuration catalog describes possible new layouts, never an existing track."""
from __future__ import annotations

import re
from . import host16_reads as R
from .mailbox import BridgeError

CATALOG = "inspect_track_creation_configurations"
COLOR = "inspect_project_track_color"
VIEW = "track_view_visibility"


def _bad(msg):
    return BridgeError("Cubase 16 track observation: "+msg, outcome="not_submitted")


def _require(s, operation, flag, rung=None):
    flags = (s.only.status.get("read_chain") or {}).get("track_features") or {}
    if flags.get(flag) is not True:
        raise _bad(f"not_available_on_build: {operation}. Nothing was submitted.")
    table = s.ladder.table().raw
    matches = [r for r in table.get("operation_levels") or () if isinstance(r,dict) and r.get("operation")==operation]
    if len(matches)!=1 or matches[0].get("refused") or not R._ok_reply(table,s.project):
        raise _bad(f"{operation} is not registered for this host")
    level = flags.get(rung) if rung else 0
    row = matches[0]
    if (type(level) is not int or row.get("level")!=level or
            (rung and row.get("switch")!="set_write_level") or
            (not rung and (row.get("switch") is not None or row.get("available_now") is not True))):
        raise _bad(f"{operation} control level or profile changed")


def catalog(s):
    _require(s,CATALOG,"creation_configurations")
    kinds = {}
    for kind in ("audio","group","fx"):
        r = s.real.call(f"{CATALOG}:{s.project.wire}:kind={kind}")
        choices = r.get("choices") if isinstance(r,dict) else None
        if (not R._ok_reply(r,s.project) or r.get("kind")!=kind or not isinstance(choices,list) or not choices
                or r.get("read_only") is not True or r.get("complete_registered_catalog") is not True
                or r.get("two_reads_stable") is not True or r.get("global_AddTrack_settings_changed") is not False
                or r.get("native_mutation_calls")!=0 or not re.fullmatch("[a-fA-F0-9]{16}",str(r.get("configuration_token")))):
            raise _bad("Incomplete or stale creation configurations for "+kind)
        ids = set()
        for c in choices:
            if (not isinstance(c,dict) or type(c.get("speaker_arrangement_id")) is not int
                    or c["speaker_arrangement_id"] in ids or type(c.get("selectable")) is not bool
                    or not isinstance(c.get("registered_native_label"),str) or not c.get("registered_native_label")
                    or not isinstance(c.get("native_speaker_position_codes"),list)
                    or len(c["native_speaker_position_codes"]) != c.get("channel_count")):
                raise _bad("Ambiguous or incomplete layout in "+kind)
            ids.add(c["speaker_arrangement_id"])
        kinds[kind] = {"configuration_token":r["configuration_token"],"choices":choices}
    return {"status":"incomplete","project_id":s.project.id,"current_channel_configuration":None,
            "reason":"This build exposes only the registered layouts for new channels, not current track formats.",
            "creation_configurations":kinds,"read_only":True,"created_tracks":0}


def _refs(s,track,tracks, *, tree=None):
    names = ([track] if track is not None else []) + list(tracks or [])
    if not names:
        return []
    nodes = R._tracks(tree if tree is not None else s.tree())
    result = set()
    for name in names:
        hits = R.match_tracks(s.project, nodes, name)
        if len(hits)!=1 or not re.fullmatch("[a-f0-9]{1,16}",hits[0]):
            raise _bad(f"{name!r} is missing or ambiguous. Use an exact project track ID.")
        result.add(hits[0])
    return sorted(result,key=lambda r:int(r,16))


def run(s, action, *, track=None, tracks=None, scope=None, checkpoint=None, **kwargs):
    if action == "read_channel_configuration":
        return catalog(s)
    reading = action == "read_color"
    if reading:
        _require(s,COLOR,"track_color_read","color_read_level")
    else:
        if action not in ("expand_folder","collapse_folder"):
            raise ValueError("Expected an explicit open or close folder operation.")
        _require(s,VIEW,"folder_visibility","folder_view_write_level")
    scoped_read = reading and scope in ("selection", "all")
    tree = None
    if scoped_read:
        if track is not None or tracks is not None:
            raise ValueError("Use an explicit track list or a selection/all scope, not both.")
        from .host16_track_lifecycle import _colour_source
        if scope == "selection":
            from .host16_track_view import _native_selection
            picked = _native_selection(s) if R.SELECTION in s.only.enabled else None
            if not picked or picked.get("selected_set_complete") is not True or not _colour_source(s.project, picked):
                raise _bad("Cubase could not identify the current selection. Pass track or tracks.")
            refs = picked["selected_track_refs"]
            # The validated selection packet already contains the folder chain.
            # Older rows without parent links still need the optional full tree.
            if all("parent_event_ref" in n for n in picked["tree"] if n.get("formal_track_compatible") is True):
                tree = {"nodes": picked["tree"]}
        else:
            tree = s.tree()
            if not _colour_source(s.project, tree) or R.tree_issues(tree, tracks_only=True, arrangement437=True):
                raise _bad("Cubase could not list all project tracks. Pass track or tracks.")
            from ..adapters.track_ops import _selection_ids
            refs = [n.get("event_ref") for n in tree["nodes"]
                    if isinstance(n, dict) and n.get("formal_track_compatible") is True]
            if _selection_ids(s.project, refs) is None:
                raise _bad("Cubase did not identify all project tracks. Pass track or tracks.")
    else:
        if reading and (track is not None or tracks):
            tree = s.tree()
        refs = _refs(s,track,tracks,tree=tree)
        scope = scope or ("tracks" if refs else "selection")
        if scope not in ("all","tracks","selection") or (scope=="tracks")!=bool(refs):
            raise ValueError("Use an explicit track list or a selection/all scope, not both.")
        if reading and not refs:
            raise _bad("Read the native track color by track, tracks, scope='selection' or scope='all'.")
    if reading:
        nodes_by_ref = {}
        tree_ok = False
        try:
            tree_snap = tree if tree is not None else s.tree()
            for n in tree_snap.get("nodes") or ():
                if isinstance(n, dict) and isinstance(n.get("event_ref"), str):
                    nodes_by_ref[n["event_ref"]] = n
            tree_ok = bool(nodes_by_ref)
        except Exception:
            nodes_by_ref = {}
        color_cache = {}
        def read_one(ref_id):
            if ref_id in color_cache:
                return color_cache[ref_id]
            r = s.native(f"{COLOR}:{s.project.wire}:track_ref={ref_id}")
            if (not R._ok_reply(r, s.project) or r.get("track_ref") != ref_id or r.get("read_only") is not True
                    or (scoped_read and not _colour_source(s.project, r))
                    or r.get("two_reads_stable") is not True or r.get("native_mutation_calls") != 0):
                raise _bad("Current formal track color could not be verified.")
            color_cache[ref_id] = r
            return r
        rows = []
        for ref in refs:
            r = read_one(ref)
            raw_own = r.get("palette_index")
            own_idx = raw_own if (r.get("index_available") is True and type(raw_own) is int and raw_own >= 0) else None
            inherited = None
            ancestor_unverified = False
            if own_idx is None:
                if not tree_ok or ref not in nodes_by_ref:
                    ancestor_unverified = True
                else:
                    seen_anc = {ref}
                    parent_ref = nodes_by_ref[ref].get("parent_event_ref")
                    while isinstance(parent_ref, str) and parent_ref in nodes_by_ref and parent_ref not in seen_anc:
                        seen_anc.add(parent_ref)
                        pnode = nodes_by_ref[parent_ref]
                        if pnode.get("formal_track_compatible") is True:
                            try:
                                pr = read_one(parent_ref)
                                if pr.get("index_available") is True and type(pr.get("palette_index")) is int and pr["palette_index"] >= 0:
                                    inherited = {
                                        "track_id": s.project.id + "." + parent_ref,
                                        "track_name": pnode.get("name"),
                                        "palette_index": pr["palette_index"],
                                    }
                                    break
                            except Exception:
                                ancestor_unverified = True
                                break
                        parent_ref = pnode.get("parent_event_ref")
            if own_idx is not None:
                source = "track_override"
                eff_idx = own_idx
                vis_note = "Explicit track color override palette index observed."
            elif inherited is not None:
                source = "inherited_from_folder"
                eff_idx = inherited["palette_index"]
                vis_note = f"No track override; inherits folder {inherited['track_name']!r} palette index {eff_idx}."
            elif ancestor_unverified:
                source = "ancestor_unverified"
                eff_idx = None
                vis_note = "No explicit track color override observed; ancestor folder color could not be verified."
            else:
                source = "cubase_default"
                eff_idx = None
                vis_note = ("No explicit track or ancestor folder color override is stored; "
                            "Cubase displays its host default color for this track type (not stored as a palette index).")
            rows.append({
                "track_id": s.project.id + "." + ref,
                "track_name": (nodes_by_ref.get(ref) or {}).get("name"),
                "color_source": source,
                "effective_palette_index": eff_idx,
                "visible_color_known": eff_idx is not None,
                "own_override": {
                    "has_override": own_idx is not None,
                    "palette_index": own_idx,
                    "custom_color_property_present": r.get("custom_color_property_present"),
                    "color_override_property_present": r.get("color_override_property_present"),
                },
                "inherited_from": inherited,
                "note": vis_note,
                **{k: r[k] for k in ("palette_index", "index_available", "custom_color_property_present",
                                     "color_override_property_present", "scope") if k in r},
            })
        return {"status": "read", "project_id": s.project.id, "tracks": rows}
    wire = f"{VIEW}:{s.project.wire}:action={action}:scope={scope}"
    if refs:
        wire += ":tracks="+",".join(refs)
    reply = s.native(wire,writes=True,checkpoint=checkpoint)
    # One native action owns all tracks and any partial result. No compensating clicks or alternate routes.
    rows = reply.get("results") if isinstance(reply,dict) else None
    valid = bool(R._ok_reply(reply,s.project) and isinstance(rows,list)
                 and reply.get("native_edit_calls")==0 and reply.get("track_count")==len(rows))
    seen, results = set(), []
    for row in rows if isinstance(rows,list) else ():
        ref = row.get("track_ref") if isinstance(row,dict) else None
        if not isinstance(ref,str) or ref in seen or (refs and ref not in refs):
            valid=False
            continue
        seen.add(ref)
        valid = valid and row.get("expanded_after") is (action=="expand_folder")
        results.append({**row,"track_id":s.project.id+"."+ref})
    valid = valid and (not refs or set(refs)==seen)
    out = {"scope":scope,"project_id":s.project.id,"results":results,"track_count":len(results),
           "view_confirmed":reply.get("view_confirmed") is True,"request_id":str(reply.get("id"))}
    if valid and ((results and reply.get("status")=="applied") or (not results and reply.get("status")=="no_matching_tracks")):
        return {**out,"status":reply["status"]}
    return {**out,"status":"incomplete","do_not_replay":True,
            "error":reply.get("error") or "Folder state not fully observed. Refresh project_overview."}
