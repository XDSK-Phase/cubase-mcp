"""Audio pages bind the selected project, parent, tree path and native capture. Geometry is never a time unit."""
from __future__ import annotations

import re
from .mailbox import BridgeError
from . import host16_reads as R


def stretch_fields435(row):
    """An absent field on older bridges is not a known unity factor."""
    if "stretch_source" not in row:
        return {}
    src, value = row.get("stretch_source"), row.get("stretch_factor")
    gaps = row.get("_reported_gaps") or {}
    if (src in ("event", "event_default") and R._num(value) and value > 0
            and (src == "event" or value == 1)
            and "stretch_source" not in gaps and "stretch_factor" not in gaps):
        return dict(stretch_source=src, stretch_factor=value)
    return dict(stretch_source="unavailable", stretch_factor=None)


def pitch_fields407(row):
    """Native direct-event pitch. No timeline or channel inference."""
    from math import isfinite, log2
    if "pitch_source" not in row:
        return {}
    src, value=row.get("pitch_source"),row.get("pitch_factor")
    if (src in ("event","event_default") and type(value) in (float,int) and value>0 and isfinite(value)
            and (src=="event" or value==1)):
        return dict(pitch_source=src, pitch_factor=value, pitch_semitones=12*log2(value))
    return dict(pitch_source="unavailable", pitch_factor=None, pitch_semitones=None)


def invalid(why, reply=None):
    msg = f"{R.AUDIO}: {why}. Read the arrangement again from offset 0. No audio was changed."
    raise BridgeError(msg, outcome="not_submitted",
                      request_id=reply.get("id") if isinstance(reply, dict) else None)


def matches(ref, item, tree_item):
    """A persistent-looking event ref alone does not establish ownership across two reads."""
    if (item.get("parent_event_ref") != tree_item.get("parent_event_ref")
            or item.get("event_path") is not None and tree_item.get("event_path") is not None
            and item["event_path"] != tree_item["event_path"]):
        invalid(f"audio event {ref} moved or its owning track changed between the tree and audio reads")


def sample(session, project, only, *, track=None, _page_refs=None):
    """Arrangement-only projection keeps the identity and owner of all off-page events."""
    events, parts, why = {}, {}, {}
    offset, token, total, clock = 0, None, None, None
    flags = (only.status.get("read_chain") or {}).get("audio_features") or {}
    fields = ":fields=details" if flags.get("details") is True else ""
    if track is not None:
        from .host import HEX_HANDLE
        if not isinstance(track,str) or not HEX_HANDLE.fullmatch(track):
            invalid("invalid track reference")
        fields += ":track=" + track
    while True:
        wire = f"{R.AUDIO}:{project.wire}{fields}" + (f":offset={offset}:expected_capture={token}" if token else "")
        reply = session.call(wire)
        if not R._ok_reply(reply, project):
            raise R._refused(R.AUDIO, reply if isinstance(reply,dict) else {}, only)
        rows = reply.get("audio_events")
        if not isinstance(rows,list) or not isinstance(reply.get("audio_parts",[]),list):
            invalid("invalid event list",reply)
        if (any(k in reply and str(reply[k]).lower().removeprefix("0x") != project.root for k in
                ("active_root","project_root","expected_root")) or reply.get("read_only") is False):
            invalid("different active project",reply)
        if (reply.get("offset",offset) != offset or reply.get("returned",len(rows)) != len(rows)
                or reply.get("capture_matches_expected") is False):
            invalid("unexpected page bounds or capture",reply)
        if reply.get("two_complete_snapshots_stable") is False:
            # A partial native census may be useful on its own. Never stitch it to another page.
            if offset or reply.get("next_offset") is not None:
                invalid("unstable native census across pages",reply)
            why["audio_capture"] = "The bridge could not confirm two complete audio snapshots."
        columns = reply.get("seconds_columns") or {}
        if not isinstance(columns,dict):
            invalid("invalid seconds column declaration",reply)
        page_clock = {k:reply.get(k) for k in ("seconds_columns","time_base_token","project_root","active_root")}
        capture = reply.get("capture_token")
        if offset:
            if (reply.get("capture_matches_expected") is not True or token != capture
                    or reply.get("matching_rows") != total or page_clock != clock):
                invalid("capture, time base, or event count changed between pages",reply)
        else:
            token, total, clock = capture, reply.get("matching_rows"), page_clock
            if total is not None and (type(total) is not int or total < 0):
                invalid("invalid audio event count",reply)
        gaps = R.bridge_unavailable(reply)
        for row in rows:
            geometry = row.get("geometry") if isinstance(row,dict) else None
            ref = geometry.get("event_id") if isinstance(geometry,dict) else None
            if (not isinstance(ref,str) or not ref or ref in events or ref in parts
                    or not isinstance(row.get("parent_event_ref"),str)
                    or track is not None and row["parent_event_ref"] != track):
                invalid("missing or different owner, duplicate or missing event identity",reply)
            if _page_refs is not None and ref not in _page_refs:
                events[ref] = {"parent_event_ref":row["parent_event_ref"]}
            else:
                events[ref] = {**geometry, "parent_event_ref":row["parent_event_ref"],
                               "_columns":columns, "_reported_gaps":gaps}
        observed = {}
        for row in reply.get("audio_parts",[]):
            ref = row.get("event_ref") if isinstance(row,dict) else None
            if not isinstance(ref,str) or not ref or ref in events or ref in observed:
                invalid("missing or duplicate audio part identity",reply)
            if track is not None and row.get("parent_event_ref") != track:
                invalid("audio Part belongs to a different track",reply)
            observed[ref] = row
        if offset and parts != observed:
            invalid("audio parts changed between pages",reply)
        parts = observed
        why.update(gaps)
        nxt = reply.get("next_offset")
        if nxt is None:
            if total is not None and len(events) != total:
                invalid("incomplete audio event count",reply)
            return events, parts, why
        if (type(nxt) is not int or nxt <= offset or nxt != offset + len(rows)
                or total is not None and nxt >= total or not isinstance(token,str)
                or re.fullmatch("[a-fA-F0-9]{1,16}",token) is None):
            invalid("invalid next offset or missing capture token",reply)
        offset = nxt



def clip_times(session, project, only, page, events, track_nodes, *, arrangement_page=False):
    """Optional observation, no single-event fallback. Never turn native lengths into seconds."""
    from .host16_audio_edit import features, GEOMETRY, _BOUNDS_PAGE, _HANDLE
    caps = features(only)
    if not all(caps.get(k) is True for k in ("clip_frame_v1", "formal_seconds", "bounds_write_token")) or caps.get("formal_read_level") != 2:
        return None
    rows = {}
    for kind, node in page:
        ref = node["event_ref"]
        if kind != "audio_event" or ref not in events:
            continue
        row = events[ref]
        matches(ref, row, node)
        parent, path = row.get("parent_event_ref"), row.get("event_path")
        if not str(track_nodes.get(parent,{}).get("native_class_family")).startswith("native_audio_track_event"):
            continue
        if type(row.get("muted")) is not bool or any(not R._num(row.get(k)) for k in (
                "native_start_parent_domain","native_length_raw","native_offset_raw")):
            continue
        if (not isinstance(parent, str) or not _HANDLE.fullmatch(parent) or not _HANDLE.fullmatch(ref)
                or not isinstance(path, list) or not 2 <= len(path) <= 64
                or any(type(n) is not int or not 0 <= n < 1 << 22 for n in path)):
            continue
        rows[ref] = f"{'.'.join(map(str,path))}@{parent}@{ref}"
    if not rows:
        return None
    from .host16_ladder import Ladder
    ladder = Ladder(session, only, project, clip_time_targets=arrangement_page)
    try:
        ladder.ensure(2)
    except BridgeError as exc:
        if exc.outcome != "not_submitted":
            raise
        for ref in rows:
            events[ref]["timing_issue"] = str(exc)
        return None
    base, suffix = f"{GEOMETRY}:{project.wire}:bounds=", ":clip_frame=1"
    pending, anchor = {}, None
    # A single cursor avoids rescanning all prior dict tombstones for each
    # event. Do not consume a key until it fits the existing wire budget.
    order = iter(tuple(rows))
    cursor = next(order)
    while rows:
        asked = {}
        size = len(base) + len(suffix) + 23
        while rows and len(asked) < min(128, _BOUNDS_PAGE):
            size += len(rows[cursor]) + bool(asked)
            if size >= 8191:
                break
            asked[cursor] = rows.pop(cursor)
            cursor = next(order, None)
        if not asked:
            invalid("audio event path exceeds request capacity")
        reply = ladder.run(base + ",".join(asked.values()) + suffix, writes=False)
        # An unrelated manual edit may already hold the history group. Keep the original
        # memory-only page intact instead of blocking the inventory or mixing page epochs.
        if (reply.get("ok") is False and reply.get("error") in (
                "known_idle_history_required","known_idle_project_history_required",
                "formal_audio_getters_require_write_level_2","formal_audio_context_not_independently_enabled")
                and reply.get("read_only") is True and reply.get("native_mutation_calls") == 0
                and reply.get("host_calls_this_request") == 0):
            for ref in (*pending,*asked,*rows):
                events[ref]["timing_issue"] = reply["error"]
            return None
        got = reply.get("requested_events")
        mark = tuple(reply.get(k) for k in ("clip_frame_history", "clip_frame_tree"))
        if (not R._ok_reply(reply, project) or reply.get("serialization_called") is not False
                or reply.get("error") or reply.get("active_root") != project.root
                or reply.get("projection") != "bounds" or type(reply.get("native_mutation_calls")) is not int
                or reply["native_mutation_calls"] != 0 or any(reply.get(k) is not True for k in (
                    "read_only","history_unchanged","references_balanced","time_verified_by_scoped_parent_getters",
                    "two_scoped_snapshots_stable"))
                or any(not isinstance(v,str) or not re.fullmatch("[0-9a-f]{1,16}",v) for v in mark)
                or anchor is not None and anchor != mark or not isinstance(got,list)
                or len(got) != len(asked) or type(reply.get("observed_Audio_events")) is not int
                or reply["observed_Audio_events"] != len(asked)):
            invalid(reply.get("error") or "unconfirmed clip frame or tree/history changed", reply)
        anchor = mark
        for row in got:
            ref = row.get("event_id") if isinstance(row,dict) else None
            if not isinstance(ref,str) or ref not in asked or row.get("event_ref") != ref:
                invalid("unexpected audio event in clip frame",reply)
            del asked[ref]
            old = events[ref]
            matches(ref,row,old)
            if (row.get("muted_scope") != "audio_event_only" or row.get("state_token") is not None
                    or row.get("write_eligible") is not False or row.get("state_token_unavailable") in (
                        "audio_event_changed_between_its_getters","Audio_frames_not_equal_in_two_reads",
                        "audio_event_left_its_track","audio_event_own_context_differs")
                    or not isinstance(row.get("event_path"),list) or any(type(i) is not int for i in row["event_path"])
                    or type(row.get("muted")) is not bool or row["muted"] != old.get("muted")
                    or any(not R._num(row.get(k)) or row[k] != old.get(k)
                           for k in ("native_start_parent_domain","native_length_raw","native_offset_raw"))
                    or any(old.get(k) is not None and old[k] != row.get(k) for k in ("source_clip","auxiliary_model","snap_raw"))
                    or old.get("gain_linear") is not None and old["gain_linear"] != row.get("gain_native_linear")):
                invalid("audio event changed between inventory and formal clip frame",reply)
            start,end,length = (row.get(k) for k in ("project_start_seconds","project_end_seconds","formal_length_seconds"))
            if (row.get("geometry_read_eligible") is not True or not all(R._num(x) for x in (start,end,length))
                    or end <= start or length <= 0):
                invalid("invalid formal clip bounds",reply)
            fact = dict(timing_status="verified", timing_source="scoped_parent_getters", muted_scope="audio_event_only",
                        project_start_seconds=start, project_end_seconds=end, duration_seconds=end-start,
                        formal_length_seconds=length)
            if row.get("clip_frame_verified") is True and not row.get("state_token_unavailable"):
                if isinstance(row.get("name"),str) and row["name"]:
                    fact.update(name=row["name"],name_source="native_event_display")
                frames,rate = row.get("source_clip_frames"), row.get("source_sample_rate")
                if type(frames) is int and frames>0 and R._num(rate) and rate>0:
                    fact.update(source_clip_frames=frames,source_sample_rate=rate)
                units = row.get("native_length_offset_unit")
                fact["native_length_offset_unit"] = units if units in ("track_time","source_frames") else "unknown"
            else:
                fact["clip_detail_issue"] = row.get("state_token_unavailable") or "display and source frame unconfirmed"
            fact.update(pitch_fields407(row))
            fact.update(stretch_fields435(row))
            pending[ref] = fact
    for ref, fact in pending.items():
        events[ref]["_clip_frame"] = fact
    return "inspect_audio_event_geometry (scoped clip pages, formal getters)"


def follow_starts(session, project, only, tree, tracks, track_ref, tempo):
    """Project seconds for direct audio events, indexed by unrounded ticks on the caller's time axis."""
    page = [("audio_event", n) for n in tree["nodes"] if isinstance(n, dict)
            and n.get("parent_event_ref") == track_ref
            and isinstance(n.get("typed_content_identity"), dict)
            and n["typed_content_identity"].get("kind") == "audio_event"]
    if not page:
        return {}
    if tempo is None:
        raise ValueError("Cubase did not report a tempo map, so audio event starts cannot be placed.")
    if R.AUDIO not in only.enabled:
        invalid("audio event start times are not available on this bridge")
    events, _, gaps = R._audio_rows(session, project, only)
    if gaps.get("audio_capture"):
        invalid(gaps["audio_capture"])
    refs = {ref for ref, row in events.items() if row.get("parent_event_ref") == track_ref}
    if len(refs) != len(page) or refs != {n.get("event_ref") for _, n in page}:
        invalid("the audio events on the follow track changed between the tree and audio capture")
    for _, n in page:
        ref = n["event_ref"]
        matches(ref, events[ref], n)
    # Same bulk parent-getter read and epoch checks as arrangement_read. No per-event calls.
    clip_times(session, project, only, page, events, tracks)
    times = {}
    for ref in refs:
        row = events[ref]
        frame = row.get("_clip_frame") or observed(row)
        start = frame.get("project_start_seconds")
        if frame.get("timing_status") not in ("verified", "start_only") or not R._num(start):
            invalid(f"unconfirmed start time on follow event {ref}: {frame.get('timing_issue') or 'missing seconds'}")
        tick = float(tempo.seconds_to_tick(start))
        if not R._num(tick) or tick in times and times[tick] != start:
            invalid("distinct audio starts could not be represented on this tempo map")
        times[tick] = float(start)
    return times


def part_details(project,row,only=None):
    """Observation is read-only. The scoped property edit obtains its own fresh proof."""
    from .host16_audio_edit import features
    feature_set=features(only) if only is not None else {}
    child_props=feature_set.get("part_child_properties") is True
    can_swap=feature_set.get("part_child_replace_clip") is True
    from .arrangement import _audio_part_children
    from .host import HEX_HANDLE
    import math
    out=observed(row)
    out.update(contents_complete=False,editable=False)
    if row.get("part_observation_v1") is not True:
        out["contents_issue"]="audio_part_observation_unavailable"
        return out
    part,track=row.get("event_ref"),row.get("parent_event_ref")
    if (row.get("part_owner_matched") is not True or part==track or
            not all(isinstance(ref,str) and HEX_HANDLE.fullmatch(ref) for ref in (part,track))):
        out.update(contents_issue=row.get("contents_issue") or "part_owner_unconfirmed",
                   timing_status="unavailable",project_start_seconds=None,project_end_seconds=None,
                   timing_issue="part_owner_unconfirmed")
        return out
    out.update(track_domain=row.get("track_domain"),part_domain=row.get("part_domain"))
    start,end,length,zero=(row.get(k) for k in ("project_start_seconds","project_end_seconds",
                                              "project_duration_seconds","part_zero_seconds"))
    timed=(row.get("timing_status")=="observed" and not row.get("timing_issue")
           and all(R._num(v) for v in (start,end,length,zero)) and end>=start and length>=0
           and math.isclose(length,end-start,abs_tol=1e-9))
    if timed:
        out.update(timing_status="observed",timing_issue=None,project_start_seconds=start,
                   project_end_seconds=end,project_duration_seconds=length,part_zero_seconds=zero,
                   native_bounds=dict(unit="project_seconds",start=start,duration=length))
    else:
        out.update(timing_status="unavailable",timing_issue=row.get("timing_issue") or "part_span_unavailable",
                   project_start_seconds=None,project_end_seconds=None)
    children=row.get("children")
    if (row.get("contents_complete") is not True or row.get("contents_issue")
            or not isinstance(children,list) or type(row.get("child_count")) is not int
            or len(children)!=row["child_count"]):
        out["contents_issue"]=row.get("contents_issue") or "part_child_inventory_incomplete"
        return out
    seen={part,track}
    items=[]
    for child in children:
        ref=child.get("event_ref") if isinstance(child,dict) else None
        if (not isinstance(ref,str) or not HEX_HANDLE.fullmatch(ref) or ref in seen
                or child.get("owner_matches_part") is not True or child.get("parent_event_ref")!=part):
            out["contents_issue"]="part_child_identity_or_owner_unconfirmed"
            return out
        seen.add(ref)
        # One malformed duration must not erase the other children's identity or timing.
        good=timed and child.get("timing_status")=="observed" and not child.get("timing_issue")
        parsed=_audio_part_children(project,{**row,"children":[child]}) if good else None
        if parsed:
            item=parsed[0]
            for key in ("editable_properties","parent_content_verified"):
                item.pop(key,None)
            item.update(timing_status="observed",timing_issue=None)
        else:
            item=dict(id=f"{project.id}.{part}.{ref}",event_ref=ref,name=child.get("name"),
                      muted=child.get("muted") if type(child.get("muted")) is bool else None,
                      timing_status="unavailable",unit=None,native_start=None,native_duration=None,
                      timing_issue=out.get("timing_issue") or child.get("timing_issue") or "child_span_unavailable")
            gain,db=child.get("gain_native_linear"),child.get("gain_db")
            if R._num(gain) and (gain==0 or (gain>0 and R._num(db))):
                item.update(gain_native_linear=gain,gain_silent=gain==0,gain_db=db if gain else None)
        item.update(kind="audio_part_child",part_id=f"{project.id}.{part}",track_id=f"{project.id}.{track}",
                    read_scope="part_context",editable=False)
        if child_props:
            # A read does not claim a particular Part is unlocked or independently owned.
            item.update(editable=None,supported_properties=["gain_db","muted"],
                        edit_action="set_properties",editability="checked_on_edit")
            if can_swap:
                item["supported_actions"]=["set_properties","replace_clip"]
        for key in ("native_start_raw","native_length_raw","native_offset_raw","length_domain","details_status",
                    "clip_descriptor_refreshed","source_clip","explicit_name_truncated"):
            if key in child:
                item[key]=child[key]
        items.append(item)
    out.update(contents_complete=True,child_count=len(items),audio_part_events=items)
    return out


def read_child(session,only,event):
    from .arrangement import audio_child_refs
    from .host import HEX_HANDLE
    R._require(only,R.AUDIO)
    project=R.observe_project(session,only)
    refs=audio_child_refs(project,event)
    if not refs:
        invalid("Audio Part child ID outside the active project")
    part,child=refs
    tree=R.read_tree(session,project,only)
    nodes=[n for n in tree["nodes"] if isinstance(n,dict) and n.get("event_ref")==part]
    if len(nodes)!=1 or (nodes[0].get("typed_content_identity") or {}).get("kind")!="audio_part":
        invalid("Audio Part is no longer in the track tree")
    node=nodes[0]
    track=node.get("parent_event_ref")
    if not isinstance(track,str) or not HEX_HANDLE.fullmatch(track) or track not in R._tracks(tree):
        invalid("Audio Part track unavailable")
    if ((only.status.get("read_chain") or {}).get("audio_features") or {}).get("details") is not True:
        invalid("Audio Part contents unavailable on this bridge")
    # Only direct events are paged. All Parts of this one track are repeated on every page.
    reply=session.call(f"{R.AUDIO}:{project.wire}:track={track}:fields=details:limit=1")
    if not R._ok_reply(reply,project):
        raise R._refused(R.AUDIO,reply if isinstance(reply,dict) else {},only)
    if (reply.get("read_only") is not True or reply.get("active_root_unchanged") is False
            or any(k in reply and str(reply[k]).lower().removeprefix("0x")!=project.root
                   for k in ("active_root","project_root")) or not isinstance(reply.get("audio_parts"),list)):
        invalid("Audio Part project or capture changed",reply)
    rows=[row for row in reply["audio_parts"] if isinstance(row,dict) and row.get("event_ref")==part]
    if len(rows)!=1:
        invalid("Audio Part missing or ambiguous",reply)
    matches(part,rows[0],node)
    facts=part_details(project,rows[0],only)
    for item in facts.get("audio_part_events",[]):
        if item["event_ref"]==child:
            return item
    invalid(facts.get("contents_issue") or "The Audio Part no longer contains this event",reply)


def observed(row):
    """Only the host's qualified columns constitute project seconds. No guessed BPM, PPQ or sample-rate conversion."""
    columns, gaps = row.get("_columns") or {}, row.get("_reported_gaps") or {}
    keys = ("project_start_seconds","project_end_seconds")
    out = {"muted":row["muted"] if type(row.get("muted")) is bool else None,
           "native_geometry_raw":R._raw_geometry(row) if row else None}
    status = row.get("timing_status")
    served = {k: isinstance(columns.get(k),dict) and columns[k].get("served") is True for k in keys}
    known = all(served.values()) or (not columns and status == "verified")
    if (known and status in (None,"verified") and all(R._num(row.get(k)) and k not in gaps for k in keys)
            and row[keys[1]] >= row[keys[0]]):
        out.update(timing_status="verified", **{k:row[k] for k in keys})
        if columns:
            out["seconds_columns"] = columns
    else:
        why = [str(v["unavailable_why"]) for v in columns.values() if isinstance(v,dict) and v.get("unavailable_why")]
        out.update(timing_status="unavailable", project_start_seconds=None, project_end_seconds=None,
                   timing_issue=row.get("timing_issue") or ", ".join(dict.fromkeys(why)) or
                   "No verified project seconds on this host. Native geometry retains its original units.")
    if (status == "start_only" and (not columns or served[keys[0]])
            and keys[0] not in gaps and R._num(row.get(keys[0]))):
        out.update(timing_status="start_only",project_start_seconds=row[keys[0]],
                   timing_issue=row.get("timing_issue") or "End time is unverified. Native length retains its own units.")
    if "details_status" in row:
        out["details_status"] = row["details_status"]
        for key in ("details_issue","details_reason","source_clip","auxiliary_model",
                    "clip_identity_verified","model_identity_verified"):
            if key in row:
                out[key] = row[key]
        for key in ("gain_linear","gain_db","snap_raw"):
            if R._num(row.get(key)):
                out[key] = row[key]
    if isinstance(row.get("event_path"),list):
        out["event_path"] = row["event_path"]
    return out


def direct(session, project, only, tree, ref):
    """Read the explicit event in place. Never infer a replacement from a stale name or positional match."""
    flags = (only.status.get("read_chain") or {}).get("audio_event_features") or {}
    if flags.get("geometry_read") is not True or not isinstance(ref,str):
        return None
    hit = [n for n in tree.get("nodes",()) if isinstance(n,dict) and n.get("event_ref")==ref]
    if len(hit)!=1 or (hit[0].get("typed_content_identity") or {}).get("kind")!="audio_event":
        return None
    node = hit[0]
    path = node.get("event_path")
    if not isinstance(path,list) or not path or any(type(v) is not int or v<0 for v in path):
        return None
    op = "inspect_audio_event_geometry"
    wire = f"{op}:{project.wire}:event_path={'.'.join(map(str,path))}:event_id={ref}"
    reply = session.call(wire)
    if not R._ok_reply(reply,project):
        raise R._refused(op,reply if isinstance(reply,dict) else {},only)
    row = reply.get("event")
    if (reply.get("active_root")!=project.root or reply.get("pid")!=project.pid or reply.get("thread")!=project.thread
            or reply.get("two_scoped_snapshots_stable") is not True or reply.get("read_only") is not True
            or reply.get("native_mutation_calls")!=0
            or reply.get("serialization_called") is not False or reply.get("history_unchanged") is False
            or reply.get("target_path_relocated_by_identity") is not False or not isinstance(row,dict)
            or row.get("event_id")!=ref or row.get("event_ref")!=ref or row.get("event_path")!=path
            or row.get("muted_scope")!="audio_event_only" or type(row.get("muted")) is not bool):
        invalid("scoped audio path, project, or read verification changed",reply)
    matches(ref,row,node)
    raw = dict(row,details_status=reply.get("status"),gain_linear=row.get("gain_native_linear"),
               snap_raw=row.get("native_snap_raw"))
    raw["timing_status"] = ("verified" if reply.get("time_verified_by_scoped_parent_getters") is True and
                            row.get("geometry_read_eligible") is True and flags.get("formal_seconds") is True else "unavailable")
    raw["timing_issue"] = reply.get("formal_time_unavailable")
    facts = observed(raw)
    for key in ("event_own_text","name","name_source","name_unavailable","name_display_confirmed",
                "gain_silent","locked","muted_scope","native_priority_start","native_priority_end",
                "fade_in_reference_present","fade_out_reference_present","audio_flags"):
        if key in row:
            facts[key] = row[key]
    facts.update(write_eligible=False,state_token=None,complete_known_payload=False,source=op,event_id=project.id+"."+ref,
                 track_id=project.id+"."+row["parent_event_ref"],
                 track_name=(R._tracks(tree).get(row["parent_event_ref"]) or {}).get("name"),
                 host=only.label,start_position=None,end_position=None)
    gaps = {"source_path":"Source reference only. No file path is established.",
            "fades":"Only fade object presence is observed.",
            "start_position":"No musical time is inferred from native geometry.",
            "end_position":"No musical time is inferred from native geometry."}
    if facts.get("timing_status")!="verified":
        gaps.update(project_start_seconds=facts["timing_issue"],project_end_seconds=facts["timing_issue"])
    if not facts.get("name"):
        gaps["name"]=facts.get("name_unavailable") or "No explicit event text."
    if (flags.get("clip_statistics") is True and R._num(row.get("source_sample_rate"))
            and row["source_sample_rate"]>0 and type(row.get("source_clip_frames")) is int and row["source_clip_frames"]>=0):
        facts.update(sample_rate=row["source_sample_rate"],source_clip_frames=row["source_clip_frames"])
    else:
        gaps["sample_rate"]=reply.get("clip_statistics_unavailable") or "No verified source sample rate."
    facts["unavailable_on_build"] = gaps
    from .host16_source_files import attach, capture
    return attach(facts, capture(session, only, project, ref, path, row.get("source_clip"), geometry=reply))
