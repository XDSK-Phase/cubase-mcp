"""Create new tracks through Cubase's own MediaBay command. Never apply over a selection."""
import math
import os
from pathlib import Path
import time

from ..core import batch_scope
from ..core.host import active_project
from ..core.mailbox import BridgeError, ModalDialogUp
from ..core.routing import read_routing
from ..core.track_preset_catalog import preview_track_preset, resolve_track_presets, search_track_presets
from .track_preset_browser import select_preset
from .track_preset_inventory import describe, snapshot, binding_changes
from .track_preset_native import inspect_job, run_command
from .preset_outputs import _same_bus_title
from .preset_outputs import internal_outputs, _peer_cache, inspect_links305
from ..core.host16_track_preset import served, wired, either, direct_load450, LOAD_DIRECT

read_routing = either(read_routing)

active_project = served(active_project)
select_preset, run_command, inspect_job = wired(select_preset), wired(run_command), wired(inspect_job)


def _guard(session, project):
    if active_project(session).id != project.id:
        raise BridgeError("Active project changed during the track-preset operation.")


def _stamp(path, *, regular=False):
    st = Path(path).stat()
    if regular:
        from stat import S_ISREG
        if not S_ISREG(st.st_mode):
            raise ValueError("The requested path is not a regular .trackpreset file.")
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns


def _preview_files318(preset, roots, offset, limit, checkpoint):
    """Offline only. Preserve the order and duplicates of a multi-instance load request."""
    from ..core.track_preset_catalog import _paths, _preset_name_lookup
    if offset < 0 or (limit is not None and limit < 1):
        raise ValueError("Use offset >= 0 and a positive page size.")
    paths = [preset] if isinstance(preset, (str, os.PathLike)) else list(preset)
    page = paths[offset:None if limit is None else offset + limit]
    lookup = name_error = None
    results = []
    for raw in page:
        if checkpoint:
            checkpoint()
        result = dict(path=None, name="")
        results.append(result)
        try:
            p = next(_paths([raw]))
            if p.is_absolute():
                path = p
            else:
                result.update(requested=str(p), name=p.stem)
                if lookup is None and name_error is None:
                    try:
                        lookup = _preset_name_lookup(roots)
                    except (OSError, ValueError, TypeError, RuntimeError) as exc:
                        name_error = str(exc)
                if name_error is not None:
                    raise ValueError(name_error)
                path = lookup(p)
            result.update(path=str(path), name=path.stem)
            if path.suffix.casefold() != ".trackpreset":
                raise ValueError("Supply a .trackpreset file.")
            first = _stamp(path, regular=True)
            data = preview_track_preset(path)
            last = _stamp(path, regular=True)
        except (OSError, ValueError, TypeError, RuntimeError) as exc:
            if result["path"] is None and isinstance(raw, str):
                result["requested"] = raw
            state = "missing" if isinstance(exc, FileNotFoundError) else "unavailable"
            result["file_observation"] = dict(state=state if result["path"] else "unresolved")
            result["preview"] = dict(status="unavailable", track_count=None, tracks=[], reason=str(exc))
            continue
        result["file_observation"] = dict(state="observed" if first == last else "changed_during_read",
                                          bytes=last[2], modified_ns=str(last[3]))
        result["preview"] = data
        if first == last and data.get("status") == "available":
            links = dict(internal=[], external=[], unresolved=[], missing_metadata=[])
            for item in data["tracks"]:
                i, dest = item["index"], item.get("output") or {}
                scope = dest.get("scope")
                if scope == "internal":
                    links["internal"].append(dict(index=i, target_index=dest["track_index"]))
                elif scope == "external":
                    links["external"].append(dict(index=i, name=dest.get("name")))
                else:
                    links["unresolved" if dest else "missing_metadata"].append(i)
            result["saved_outputs"] = links
    end = offset + len(results)
    return dict(total=len(paths), offset=offset, results=results, next_offset=end if end < len(paths) else None)


def _visible_comparison365(preview, row, *, after_load):
    """Compare only the files and live slot/route evidence in this instance. No second pass in Cubase."""
    import re
    if preview.get("status") != "available":
        row["visible_comparison"] = {"scope": "file_metadata_unavailable"}
        return
    # binding_changes reports both track IDs and channel IDs. Do not use
    # a pre-change slot or route as current evidence for that endpoint.
    channels = row.get("channels", ())
    changed = set(row.get("changed_links") or ())
    stale = changed | {c["id"] for c in channels if c.get("id") and c.get("track_id") in changed}
    linked = {}
    for channel in channels:
        if (index := channel.get("preset_index")) is not None:
            present = (index not in linked and channel.get("id") not in stale
                       and channel.get("track_id") not in changed and not channel.get("track_binding_conflict"))
            linked[index] = channel if present else None

    def identity(value):
        if isinstance(value, str) and re.fullmatch(r"[a-fA-F0-9]{32}", value) and value != "0" * 32:
            return value.upper()

    classes = dict(expected=0, matched=0, different=0, unobserved=0, exceptions=[])
    def compare(index, section, slot, stored, actual, channel):
        classes["expected"] += 1
        expected = identity(stored)
        state = "occupied" if section == "Inserts" else "loaded"
        actual = actual or {}
        observed = identity(actual.get("class_id"))
        if (not channel.get("track_id") or not channel.get("id") or channel.get("track_binding") != "native"
                or actual.get("state") != state or actual.get("slot_identity_verified") is False
                or actual.get("same_instance_verified") is False
                or (actual.get("plugin_class_id") and identity(actual["plugin_class_id"]) != observed)
                or actual.get("external_hardware") or actual.get("plugin_id_why") == "slot_instance_changed_while_reading"
                or actual.get("slot_index", slot) != slot or actual.get("channel_id", channel["id"]) != channel["id"]):
            observed = None
        if expected and observed == expected:
            classes["matched"] += 1
            return
        key = "different" if expected and observed else "unobserved"
        classes[key] += 1
        classes["exceptions"].append(dict(index=index, section=section, slot_index=slot,
                                          expected=expected, observed=observed, comparison=key))
        # A positive contradiction belongs to read-only inspect. Loading has already run.
        # Do not change its batch flow, write receipts, routing decisions or retry semantics.
        if key == "different" and not after_load and section == "Inserts":
            issue = f"{index}:insert_class_mismatch"
            if issue not in row["issues"]:
                row["issues"].append(issue)

    routes = dict(expected=0, bound=0, different=0, unconfirmed=0, links=[])
    pending = row.get("unconfirmed_internal_output") or {}
    uncertain = after_load and (row.get("result_unknown") or row.get("outcome") == "unknown")
    if after_load:
        routes["separate_assignments"] = len(row.get("restored_internal_outputs", ()))
        routes["unconfirmed_assignment"] = True if pending else (None if uncertain else False)
    for spec in preview["tracks"]:
        index = spec["index"]
        source = linked.get(index) or {}
        if spec.get("instrument_class_id") or spec.get("instrument"):
            compare(index, "Instrument", 0, spec.get("instrument_class_id"), source.get("instrument"), source)
        slots = {}
        for cell in source.get("inserts", ()):
            k = cell["slot"]
            slots[k] = cell if k not in slots else None
        for ins in spec.get("inserts", ()):
            k = ins["slot"]
            compare(index, "Inserts", k - 1, ins.get("class_id"), slots.get(k), source)
        output = spec.get("output") or {}
        if output.get("scope") != "internal":
            continue
        routes["expected"] += 1
        target_index = output.get("track_index")
        dest = linked.get(target_index) or {}
        live = source.get("output") or {}
        binding = source.get("output_binding") or {}
        bus = live.get("native_id")
        result = "unconfirmed"
        if (source.get("track_binding") == dest.get("track_binding") == "native"
                and (not pending or pending.get("source") != source.get("id"))
                and (not uncertain or pending.get("source"))
                and source.get("id") and dest.get("id") and source.get("id") != dest.get("id")
                and source.get("track_id") and dest.get("track_id")
                and binding.get("menu_source_channel_id") not in stale
                and "closing_output" not in source and type(bus) is int and bus > 0
                and live.get("id") == f"{source['id']}/output/outputBus/{bus}"
                # The current output number and the provisional map are not a
                # target identity. Never fill native_destination from either.
                and str(binding.get("native_destination")) == str(bus)):
            if (binding.get("channel_id") == dest.get("id")
                    and binding.get("basis") not in ("unique_mixer_label_and_route_readback",
                        "duplicate_bus_label", "conflicting_bus_owners", "different_native_destination")
                    and row.get("internal_destinations", {}).get(str(bus)) == dest["id"]):
                result = "bound"
            elif (binding.get("basis") == "different_native_destination"
                  and not binding.get("channel_id") and binding.get("expected_channel_id") == dest.get("id")
                  and re.fullmatch(r"[1-9][0-9]*", str(binding.get("expected_native_destination")))
                  and str(binding["expected_native_destination"]) != str(bus)):
                result = "different"
        routes[result] += 1
        routes["links"].append(dict(index=index, target_index=target_index, observed=result))
    row["visible_comparison"] = dict(scope="plugin_classes_and_internal_outputs",
                                    observation="after_load" if after_load else "inspect",
                                    plugin_classes=classes, internal_outputs=routes,
                                    original_wiring_verified=False, plugin_state_verified=False,
                                    audio_verified=False)


def _error(row, exc):
    if isinstance(exc, ModalDialogUp):
        row.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
    if getattr(exc, "outcome", None) == "unknown":
        row.update(status="incomplete", outcome="unknown", result_unknown=True, automatic_retry_allowed=False)
    if getattr(exc, "pending_batch", None) is not None:
        row["pending_batch"] = exc.pending_batch
    if getattr(exc, "request_id", None):
        row.update(request_id=str(exc.request_id))
    row["error"] = str(exc)


def _watch(studio, session, project, before, row, preview, timeout, checkpoint):
    # A returned command can still be materializing tracks. Observe only, never replay.
    deadline = time.monotonic() + timeout
    desired = preview.get("track_count")
    delay = .06
    while True:
        if checkpoint:
            checkpoint()
        inv = snapshot(studio, session, project)
        delta = inv.delta(before)
        row.update(delta)
        if (delta["missing_prior_ids"] or
                (delta["track_ids"] and (not desired or len(delta["track_ids"]) >= desired))
                or time.monotonic() >= deadline):
            return inv, delta
        time.sleep(delay)
        delay = min(.55, delay * 1.6)


def _same_membership(a, b):
    return (set(a["track_ids"]) == set(b["track_ids"])
            and set(a["channel_ids"]) == set(b["channel_ids"])
            and a["missing_prior_ids"] == b["missing_prior_ids"])


def _saved_outputs_summary(preview):
    links = dict(internal=[], external=[], unresolved=[], missing_metadata=[])
    if not isinstance(preview, dict) or preview.get("status") != "available":
        return links
    for item in preview.get("tracks") or ():
        i, dest = item["index"], item.get("output") or {}
        scope = dest.get("scope")
        if scope == "internal":
            links["internal"].append(dict(index=i, target_index=dest["track_index"], name=dest.get("name")))
        elif scope == "external":
            links["external"].append(dict(index=i, name=dest.get("name")))
        else:
            links["unresolved" if dest else "missing_metadata"].append(i)
    return links


def _load_one(studio, session, project, row, preview, stamp, timeout, checkpoint, previous, *,
              recent_peers=None, restore_outputs=True):
    path = row["path"]
    if preview.get("status") == "available":
        row["file_saved_outputs"] = _saved_outputs_summary(preview)
    _guard(session, project)
    direct = project.supports(LOAD_DIRECT)
    if direct:
        row["load_method"] = "native_file_direct"
        before = snapshot(studio, session, project)
        _guard(session, project)
        if _stamp(path) != stamp:
            raise BridgeError("Track preset changed before native load. Search for the current file again.")
        row.update(status="incomplete", outcome="unknown", automatic_retry_allowed=False)
        try:
            job = direct_load450(session, project, path, checkpoint=checkpoint)
        except (BridgeError, ModalDialogUp) as exc:
            if isinstance(exc, ModalDialogUp) or exc.outcome == "not_submitted":
                row.update(status="not_submitted", outcome="not_submitted")
            raise
        row["native_load"] = job
        if job.get("request_id"):
            row["request_id"] = job["request_id"]
    else:
        row["load_method"] = "mediabay_command"
        chosen = select_preset(session, project, path, timeout=timeout, checkpoint=checkpoint)
        if chosen.get("status") != "selected":
            row.update(browser=chosen, error=chosen.get("error") or "No exact MediaBay selection.")
            if chosen.get("busy"):
                row.update(busy=True, reason=chosen.get("reason"))
            return
        if not os.path.samefile(chosen["path"], path):
            raise BridgeError("MediaBay selection does not identify the requested file.")
        if chosen.get("activations"):
            row["browser_activations"] = chosen["activations"]
        if chosen.get("project_view"):
            row["project_view_preserved_at_selection"] = True
        before = snapshot(studio, session, project)
        _guard(session, project)
        if _stamp(path) != stamp:
            raise BridgeError("Track preset changed during selection. Search for the current file again.")
        row.update(status="incomplete", outcome="unknown", automatic_retry_allowed=False)
        try:
            job = run_command(session, project, "create", timeout=timeout,
                              checkpoint=checkpoint, selection=chosen,
                              remember=lambda ticket: setattr(studio, "_last_track_preset_job", ticket))
        except (BridgeError, ModalDialogUp) as exc:
            if isinstance(exc, ModalDialogUp) or exc.outcome == "not_submitted":
                row.update(status="not_submitted", outcome="not_submitted")
            raise
        row["job"] = job
    if job.get("busy"):
        row.update(busy=True, reason=job.get("reason"))
    if job["state"] == "not_submitted" and not job.get("dispatch_attempted"):
        row.update(status="not_submitted", outcome="not_submitted", error=job.get("error"))
        return
    if job["state"] != "returned" or not job.get("dispatch_attempted"):
        if direct:
            row.update(error=job.get("error") or
                       "Direct native track preset load outcome is unknown. Inspect project_overview before loading again.")
        else:
            row.update(error=job.get("error") or "Load still pending. Use action='job' and inspect the project.")
        return
    inv, delta = _watch(studio, session, project, before, row, preview, timeout, checkpoint)
    if not delta["track_ids"] and not delta["channel_ids"]:
        row.update(error=job.get("error") or "No new tracks observed. Check the project before another load.")
        return
    row.update(outcome="new_ids_observed")
    if delta["missing_prior_ids"]:
        row.update(error="Existing identities disappeared. Review the current project before continuing.")
        return
    row.update(describe(session, project, inv, delta, preview, checkpoint, previous))
    if hasattr(type(session), "bound_project16"):
        # Observed after creation, not a statement about the instant of creation.
        # Output dicts can be replaced or retitled by subsequent menu refreshes.
        saved = {e["index"]: e["output"]["track_index"] for e in preview.get("tracks", ())
                 if (e.get("output") or {}).get("scope") == "internal"}
        if saved:
            mapped = {c["preset_index"]:c for c in row["channels"] if "preset_index" in c}
            row["internal_outputs_before_restore"] = [
                dict(index=i, target_index=j, source=mapped.get(i,{}).get("id"), group=mapped.get(j,{}).get("id"),
                     observed=dict(mapped[i]["output"]) if mapped.get(i,{}).get("output") else None)
                for i,j in saved.items()]
    closing = snapshot(studio, session, project)
    _guard(session, project)
    if not _same_membership(closing.delta(before), delta):
        row.update(error="Track or mixer membership changed during verification.", closing=closing.delta(before))
        return
    claims = ()
    if hasattr(type(session), "bound_project16"):
        wanted = {edge.get("track_index") for item in preview.get("tracks", ())
                  if (edge := item.get("output") or {}).get("scope") == "internal"}
        claims = {c["id"] for c in row["channels"] if c.get("preset_index") in wanted}
    if changed := binding_changes(inv, closing, delta, claimed_outputs=claims):
        row.update(error="The native track-to-channel links changed before routing. No output was assigned.",
                   changed_links=changed)
        row["issues"].append("native_links_changed_before_routing")
        return
    if restore_outputs and not job.get("error") and row["issues"] and _stamp(path) == stamp and job.get("native_result") == 0:
        options = {"recent_peers": recent_peers} if recent_peers is not None else {}
        internal_outputs(session, project, closing, row, preview, checkpoint, previous, create=True, **options)
        if row.get("unconfirmed_internal_output"):
            row["error"] = row["routing_note"]
            return
        if row.get("restored_internal_outputs"):
            for channel in row["channels"]:
                if not channel.get("output"):
                    continue
                if checkpoint:
                    checkpoint()
                observation = read_routing(session, project, channel["id"], "output")
                fresh = observation["current"]
                if fresh == channel["output"] and observation.get("current_name_status"):
                    channel["output_name_status"] = observation["current_name_status"]
                    if observation.get("current_name_source"):
                        channel["output_name_source"] = observation["current_name_source"]
                if fresh != channel["output"]:
                    channel["closing_output"] = fresh
                    row["issues"].append("output_changed_after_preset_routing")
            settled = snapshot(studio, session, project)
            final = settled.delta(before)
            _guard(session, project)
            if not _same_membership(final, delta):
                row.update(error="Track or mixer membership changed after preset routing.", closing=final)
                return
            if changed := binding_changes(closing, settled, delta, claimed_outputs=claims):
                row.update(error="Track-to-channel links changed during routing. Keep the individual assignment receipts.",
                           changed_links=changed)
                row["issues"].append("native_links_changed_after_routing")
                return
    elif not restore_outputs:
        row["restore_outputs_skipped"] = True
        row["restored_internal_outputs"] = []
    if direct:
        row.setdefault("restored_internal_outputs", [])
    if (not restore_outputs and not job.get("error") and _stamp(path) == stamp
            and job.get("native_result") == 0 and row["issues"]
            and all(i.endswith((":internal_output_unverified", ":ambiguous_bus_identity", ":external_output_unverified"))
                    for i in row["issues"])):
        row.update(status="applied", outcome="created_without_output_restore", outputs_restored=False)
        return
    if job.get("error") or row["issues"] or _stamp(path) != stamp:
        row.update(error=job.get("error") or "New IDs observed. Preset topology could not be fully confirmed.")
        return
    row.update(status="applied", outcome="structure_verified")
    # Do not downgrade a verified creation into a request to load again.
    # No extra census: compare just the two saved snapshots of the older channel.
    if recent_peers and row.get("restored_internal_outputs"):
        for peer, token in recent_peers.values():
            cid = peer["id"]
            if any((ch := frame.channels.get(cid)) is None or ch.get("track_binding_conflict")
                   or ch.get("name") != peer["name"] or ch.get("role") != "GroupChannel"
                   for frame in (before, settled)):
                continue
            try:
                _peer_cache(session, project, row, peer, token, checkpoint)
            except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
                info = row["same_name_group_menus"][-1]
                info["reason"] = "Optional peer menu not confirmed. Do not repeat the preset load."
                if getattr(exc, "request_id", None):
                    info["request_id"] = str(exc.request_id)
                if isinstance(exc, ModalDialogUp) or getattr(exc, "busy", False):
                    info["busy"] = True
                break



def _load(studio, session, project, paths, previews, timeout, checkpoint, *, restore_outputs=True, allow_mediabay=True):
    results, prior = [], {}
    reply = dict(project_id=project.id, status="applied", results=results, automatic_retry_allowed=False)
    for index, path in enumerate(paths, 1):
        preview, stamp = previews[path]
        row = dict(instance=index, path=path, status="not_submitted", outcome="not_submitted",
                   expected_track_count=preview.get("track_count"))
        results.append(row)
        try:
            direct_ok = project.supports(LOAD_DIRECT)
            if not direct_ok and not allow_mediabay:
                raise BridgeError("Loading through MediaBay requires a foreground-capable profile.",
                                  outcome="not_submitted")
            if not (direct_ok or all(project.supports(op) for op in ("track_preset_native", "inspect_track_preset_job"))):
                raise BridgeError("This bridge does not advertise native track preset loading. "
                                  "Use MediaBay to create the tracks or load the matching bridge.",
                                  outcome="not_submitted")
            # Repeated loads within one request already have a final refresh pass below.
            options = {"recent_peers": {}} if len(paths) == 1 and hasattr(type(session), "bound_project16") else {}
            _load_one(studio, session, project, row, preview, stamp, timeout, checkpoint, prior,
                      restore_outputs=restore_outputs, **options)
        except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
            _error(row, exc)
        finally:
            if scope := batch_scope.current():
                scope.reset()
        if row["status"] != "applied":
            reply.update(status="not_submitted" if index == 1 and row["status"] == "not_submitted" else "incomplete",
                         error=row.get("error"), stopped_at=index,
                         recovery="Check job and new IDs first. Cubase owns undo. No automatic retry, track "
                                  "deletion, project switch or plug-in replacement was performed.")
            if row["status"] == "not_submitted" and row.get("load_method") == "native_file_direct":
                reply["recovery"] = ("Direct native track preset load stopped before submission. "
                                     "No tracks were created for this instance. Resolve the refusal "
                                     "and submit only the outstanding instances.")
            elif row.get("load_method") == "native_file_direct" and row.get("outcome") != "new_ids_observed" and not row.get("restored_internal_outputs"):
                rid_note = f" (request_id={row['request_id']})" if row.get("request_id") else ""
                reply["recovery"] = (f"Direct native track preset load outcome is unknown{rid_note}. "
                                     "Do not load the preset again blindly. Inspect current project tracks "
                                     "with project_overview first. Cubase owns undo. No automatic retry, "
                                     "track deletion, project switch or plug-in replacement was performed.")
            elif row["status"] == "not_submitted" and "browser" in row and "job" not in row:
                reply["recovery"] = ("MediaBay selection stopped before Create for this instance. "
                                     "There is no creation job for it. Resolve the selection issue "
                                     "and submit only the outstanding instances.")
            elif row.get("outcome") == "new_ids_observed" or row.get("restored_internal_outputs"):
                reply["recovery"] = ("New IDs were observed. Do not load the preset again. "
                                     "Review this instance's receipts, then use action='inspect' with "
                                     "the preset and the returned track_ids and channel_ids. Cubase owns undo.")
            for key in ("pending_batch", "request_id", "dialogs"):
                if key in row:
                    reply[key] = row[key]
            if row.get("outcome") == "unknown":
                reply.update(result_unknown=True)
            if row.get("busy"):
                reply.update(busy=True, reason=row.get("reason"))
            results.extend(dict(instance=j, path=p, status="not_run") for j, p in enumerate(paths[index:], index+1))
            break
        prior.update(row["internal_destinations"])
    # The final creation can retarget a previous output. Check the earlier instances once,
    # with their own channel IDs. Refresh stale display caches for new homonyms
    # during load, so later inspect never needs a mutating prepare request.
    if restore_outputs and len(results) > 1 and reply["status"] == "applied":
        try:
            bus_labels = [c["name"].strip().casefold() for instance in results for c in instance["channels"]
                          if c["role"] in ("GroupChannel", "FxChannel")]
            duplicates = {n for n in set(bus_labels) if bus_labels.count(n) > 1}
            for old in results[:-1]:
                refresh = any(c["role"] in ("GroupChannel", "FxChannel")
                              and c["name"].strip().casefold() in duplicates for c in old["channels"])
                # Keep only this 16 instance's prepared menus. No second request, even when the Group row is last.
                menus = {} if refresh and hasattr(type(session), "bound_project16") else None
                def changed(c, current):
                    c["closing_output"] = current
                    old["issues"].append("output_changed_during_batch")
                    old.update(status="incomplete", outcome="route_changed")
                    reply.update(status="incomplete", error="Earlier routing changed during the batch.")
                try:
                    for c in old["channels"]:
                        if not c.get("output"):
                            continue
                        if checkpoint:
                            checkpoint()
                        observation = read_routing(session, project, c["id"], "output",
                                                  prepare_choices=refresh, checkpoint=checkpoint)
                        if menus is not None:
                            menus[c["id"]] = observation
                        elif observation["current"] != c["output"]:
                            changed(c, observation["current"])
                finally:
                    if menus:
                        for c in old["channels"]:
                            if c["id"] not in menus:
                                continue
                            current = menus[c["id"]]["current"]
                            if current == c["output"]:
                                continue
                            if _same_bus_title(c, current, old, results, prior, menus):
                                c.update(output_label_before_refresh=c["output"]["name"], output=current,
                                         output_name_status="checked_menu_id", output_name_source="prepared_menu")
                                c["output_binding"]["basis"] = "complete_source_and_group_menus"
                            else:
                                changed(c, current)
            _guard(session, project)
        except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
            reply.update(status="incomplete", final_routes_verified=False)
            _error(reply, exc)
        reply.update(final_routes_verified=reply["status"] == "applied")
    reply.update(instances_verified=sum(r["status"] == "applied" for r in results))
    return reply


def _instance_summary452(item: dict) -> dict | None:
    if not isinstance(item, dict) or item.get("status") != "applied" or not isinstance(item.get("channels"), list):
        return None
    channels = item["channels"]
    by_ch = {c.get("id"): c for c in channels if isinstance(c, dict) and c.get("id")}
    track_rows = []
    seen_tids = set()
    for c in channels:
        if not isinstance(c, dict):
            continue
        tid = c.get("track_id")
        if tid:
            seen_tids.add(tid)
        inst = c.get("instrument") if isinstance(c.get("instrument"), dict) else None
        inserts = []
        for ins in c.get("inserts") or ():
            if isinstance(ins, dict):
                inserts.append({
                    "slot": ins.get("slot"),
                    "plugin_name": ins.get("plugin_name") or ins.get("name"),
                    "plugin_id": ins.get("plugin_id"),
                    "bypassed": ins.get("bypassed"),
                })
        out_info = c.get("output") if isinstance(c.get("output"), dict) else None
        binding = c.get("output_binding") if isinstance(c.get("output_binding"), dict) else None
        row = {
            "track_id": tid,
            "channel_id": c.get("id"),
            "name": c.get("name"),
            "role": c.get("role"),
            "output_name": out_info.get("name") if out_info else None,
            "output_native_id": out_info.get("native_id") if out_info else None,
            "output_bound_channel_id": binding.get("channel_id") if binding else None,
        }
        if inst and inst.get("plugin_id"):
            row["instrument"] = {
                "plugin_name": inst.get("plugin_name") or inst.get("name"),
                "plugin_id": inst.get("plugin_id"),
            }
        if inserts:
            row["inserts"] = inserts
        track_rows.append(row)
    for t in item.get("tracks") or ():
        if isinstance(t, dict) and t.get("id") and t["id"] not in seen_tids:
            track_rows.append({
                "track_id": t.get("id"),
                "channel_id": t.get("channel_id"),
                "name": t.get("name"),
                "role": t.get("kind"),
            })
    routes = []
    for r in item.get("restored_internal_outputs") or ():
        if not isinstance(r, dict):
            continue
        src_ch = by_ch.get(r.get("source")) or {}
        grp_ch = by_ch.get(r.get("group")) or {}
        cur = r.get("current") if isinstance(r.get("current"), dict) else {}
        routes.append({
            "source_track_id": src_ch.get("track_id"),
            "source_channel_id": r.get("source"),
            "source_name": src_ch.get("name"),
            "group_track_id": grp_ch.get("track_id"),
            "group_channel_id": r.get("group"),
            "group_name": grp_ch.get("name"),
            "destination_name": cur.get("name"),
            "destination_native_id": cur.get("native_id"),
            "status": r.get("status"),
        })
    return {
        "instance": item.get("instance"),
        "status": item.get("status"),
        "outcome": item.get("outcome"),
        "tracks": track_rows,
        "internal_routes": routes,
    }


def exchange(studio, action="search", *, preset=None, roots=None, query="", preview=False, offset=0, limit=20,
             track_ids=None, channel_ids=None, job_id=None, timeout=15., checkpoint=None,
             output_path=None, tracks=None, overwrite=False, restore_outputs=True, allow_mediabay=True):
    if output_path is not None or tracks is not None or overwrite:
        raise ValueError("output_path, tracks and overwrite are only valid with action='save' on Cubase 16.")
    if type(restore_outputs) is not bool:
        raise ValueError("restore_outputs must be true or false.")
    if restore_outputs is False and action != "load":
        raise ValueError("restore_outputs is only valid with action='load'.")
    if action == "search":
        if (preset is not None and preview and not (query or track_ids or channel_ids or job_id)
                and str(getattr(studio, "_session_host_version", lambda: "")()).partition(".")[0] == "16"):
            return _preview_files318(preset, roots, offset, limit, checkpoint)
        if preset is not None or track_ids or channel_ids or job_id:
            raise ValueError("Use query for search. Pass preset to load or inspect.")
        return search_track_presets(query, roots=roots, offset=offset, limit=limit, preview=preview)
    if action not in ("load", "inspect", "job"):
        raise ValueError("Choose search, load, inspect, job, save or restore_outputs.")
    if query or preview or offset:
        raise ValueError("query, preview and offset are search options.")
    if action != "inspect" and (track_ids or channel_ids):
        raise ValueError("Only inspect accepts track_ids and channel_ids. Load always creates new tracks.")
    if action == "job":
        token = job_id if job_id is not None else getattr(studio, "_last_track_preset_job", None)
        if not token or preset is not None:
            raise ValueError("Use the command's job_id or query the latest creation job on this connection.")
        with batch_scope.fresh_reads(), studio.mailbox.session() as session:
            return inspect_job(session, token)
    elif job_id is not None or not preset:
        raise ValueError("Supply preset as a path, unique name or ordered list.")
    paths = resolve_track_presets(preset, roots=roots) if preset else []
    if action == "inspect" and (len(paths) != 1 or not (track_ids or channel_ids)):
        if str(getattr(studio, "_session_host_version", lambda: "")()).partition(".")[0] == "16":
            raise ValueError("Inspect one preset with track_ids or channel_ids or both from a single instance.")
        raise ValueError("Inspect one preset with the track_ids and channel_ids of its instance.")
    if action == "load" and (not math.isfinite(timeout) or timeout <= 0 or not paths):
        raise ValueError("Use a positive wait time and at least one preset.")
    previews = {}
    for path in dict.fromkeys(paths):
        stamp = _stamp(path)
        previews[path] = preview_track_preset(path), stamp
    with batch_scope.fresh_reads(), studio.mailbox.session() as session:
        project = active_project(session)
        if action == "load":
            result = _load(studio, session, project, paths, previews, timeout, checkpoint,
                           restore_outputs=restore_outputs, allow_mediabay=allow_mediabay)
            summaries = []
            for item in result["results"]:
                if hasattr(type(session), "bound_project16") and "channels" in item:
                    _visible_comparison365(previews[item["path"]][0], item, after_load=True)
                summary = _instance_summary452(item)
                if summary is not None:
                    item["instance_summary"] = summary
                    summaries.append(summary)
            if summaries:
                result["instance_summaries"] = summaries
                if any(len(item.get("track_ids") or []) > 1 and item.get("channel_ids")
                       for item in result["results"]):
                    result["channel_match"] = ("Use results[i].tracks[j].channel_id for that track. "
                                               "track_ids and channel_ids have independent order.")
            return result
        delta = dict(track_ids=list(track_ids or []), channel_ids=list(channel_ids or []))
        by_selection = hasattr(type(session), "bound_project16") and track_ids == ["@selected"]
        for key, ids in delta.items():
            if by_selection and key == "track_ids":
                continue
            if len(set(ids)) != len(ids) or any(not i.startswith(project.id + ".") for i in ids):
                raise ValueError("Use distinct IDs observed in this project.")
        if by_selection:
            from ..core.host16_track_preset import readers
            inv, delta["track_ids"] = readers(session).selected_snapshot320()
            delta["track_id_source"] = "project_selection"
            if channel_ids is not None:
                # Both arguments mean intersection. Never inspect the slots of an unselected
                # namesake. A missing JOIN isn't evidence that another instance owns a channel.
                from .track_preset_inventory import _visible_owners
                selected = set(delta["track_ids"])
                owners = _visible_owners(inv)
                keep, matched, outside = [], set(), []
                for cid in delta["channel_ids"]:
                    candidate = owners.get(cid, set())
                    if (cid in inv.channels and len(candidate) == 1 and candidate <= selected
                            and not inv.channels[cid].get("track_binding_conflict")):
                        keep.append(cid)
                        matched.update(candidate)
                    else:
                        outside.append(cid)
                delta["requested_channel_ids"] = delta["channel_ids"]
                delta["selected_track_ids"] = delta["track_ids"]
                delta["track_ids"] = [tid for tid in delta["track_ids"] if tid in matched]
                delta["channel_ids"] = keep
                delta["unmatched_selected_channel_ids"] = outside
        else:
            inv = snapshot(studio, session, project)
        if hasattr(type(session), "bound_project16") and (track_ids is None) != (channel_ids is None):
            from .track_preset_inventory import _complete_inspect_ids318
            delta = _complete_inspect_ids318(inv, delta)
        # Scope menu evidence to this 16 inspect. A 15 session and the load path keep their own contract.
        evidence = {"inspect_menus": {}} if hasattr(type(session), "bound_project16") else {}
        if evidence:  # 16 only. Explicit IDs have the same competing names as a selected set.
            evidence["inspect_association"] = {}
        observed = describe(session, project, inv, delta, previews[paths[0]][0], checkpoint, **evidence)
        internal_outputs(session, project, inv, observed, previews[paths[0]][0], checkpoint, **evidence)
        if evidence:
            inspect_links305(inv, observed, previews[paths[0]][0], evidence["inspect_menus"])
            _visible_comparison365(previews[paths[0]][0], observed, after_load=False)
        _guard(session, project)
        return dict(project_id=project.id, path=paths[0], **delta, **observed,
                    status="verified" if not observed["issues"] else "incomplete")
