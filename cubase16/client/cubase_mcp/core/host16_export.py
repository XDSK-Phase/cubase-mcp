"""R20-C: audio_export_render on Cubase 16. `v` is the studio view of facade16 (15 methods, 16 sessions).

Differences from the 15 body: while the bridge has a sandbox folder (trial ladder), the export and the render write only
inside it; without one, any existing folder, as 15. Playback and recording are left as they are, as on 15. A bridge with the
export observer (inspect_write_ladder: project_rungs.export.status_observer) shows a running export to mixdown_status, as on 15.
"""
from __future__ import annotations

from pathlib import Path
import re
import sys
import time

from . import host16_contract as C
from .mailbox import BridgeError, ModalDialogUp, RUNNING_REQUEST_CAP_SECONDS

SIGNAL = {"dry": "dry", "channel_settings": "wet", "complete_signal_path": "complete",
          "complete_signal_path_master_fx": "complete_master_fx"}


def _refuse(s, what, cause, extra=""):
    return s.refused("start", s.ladder.refuse(what, cause, extra=extra), True)


def _directory_scope(s, what: str, creating: bool):
    """The native folder persists across client reconnects. Use both boundaries before mkdir."""
    configured = C.sandbox_path()
    local = Path(configured) if configured else None
    if local is not None and not (local.is_absolute() and local.is_dir()):
        raise ValueError(f"The configured Cubase 16 sandbox must be an existing absolute folder: {local}.")
    table = s.ladder.table(fresh=True) if creating else s.ladder.table()
    scope = table.raw.get("project_rungs")
    if not isinstance(scope, dict):
        scope = {}
    area, flag = {"Mixdown": ("export", "new_wav_directory_v1"),
                  "Rendered": ("render_in_place", "new_render_directory_v1")}.get(what, (None, None))
    details = scope.get(area)
    ordinary = (flag is not None and "sandbox_root" in scope and isinstance(details, dict)
                and details.get(flag) is True)
    bound = scope.get("sandbox_root")
    if bound is not None and scope.get("smf_file_scope") == "document_parent":
        if local is not None:
            raise ValueError("The Close directory is not a configured sandbox. No export was submitted.")
        if ordinary and C.close_parent_only(scope, getattr(s.ladder, "only", None)):
            bound = None
    if bound is not None:
        if not isinstance(bound, str) or not bound or not Path(bound).is_absolute() or not Path(bound).is_dir():
            raise ValueError("Cubase 16 reported an unavailable sandbox folder. No directory was created.")
        root = Path(bound)
        if local is not None:
            if local.resolve().is_relative_to(root.resolve()):
                root = local
            elif not root.resolve().is_relative_to(local.resolve()):
                raise ValueError("The configured Cubase 16 sandbox and the bridge's current folder do not overlap. "
                                 "No folder was created. Use the folder already bound to this session.")
        return root, True
    return local, local is not None or ordinary


def _base(s, root: Path | None) -> Path | None:
    if root is not None:
        return root
    from . import host16_project as P
    try:
        path = P.document(s.real, s.project)["path"]
    except BridgeError:
        return None
    return Path(path).parent if path else None


class _NewDirectory(str):
    """Only an empty directory we actually created, with its original file identity, can be removed."""
    def __new__(cls, target):
        value = super().__new__(cls, str(target))
        value.owned = []
        return value


def _drop(created: str | None) -> None:
    for location, key in reversed(getattr(created, "owned", ())):
        try:
            st = location.stat(follow_symlinks=False)
            if st.st_ino and (st.st_dev, st.st_ino) == key:
                location.rmdir()
        except OSError:
            pass


def _folder(s, directory: str | None, what: str) -> tuple[str, str | None]:
    """Share Cubase 15's two-level project folder convenience within the actual export scope."""
    target = Path(directory).expanduser() if directory is not None else None
    if target is not None and not target.is_absolute():
        raise ValueError("directory must be an absolute folder path.")
    creating = target is None or not target.is_dir()
    root, can_create = _directory_scope(s, what, creating)
    if target is not None and root is not None and not target.resolve().is_relative_to(root.resolve()):
        raise ValueError("The requested output folder is outside the active Cubase 16 sandbox. No file was written.")
    if not creating:
        return str(target), None
    if not can_create:
        raise ValueError("This Cubase 16 build has no active export folder for this operation. "
                         f"Use an existing permitted directory or configure {C.SANDBOX_ENV}. No directory was created.")
    base = _base(s, root)
    if target is None:
        if base is None:
            raise ValueError("Nothing was written: pass directory=<an existing folder>. The active project has no saved path.")
        target = base / what
    path = target.resolve()
    if base is None or not base.is_dir():
        raise ValueError(f"Nothing was written: the folder {str(target)!r} does not exist. Pass an existing folder.")
    allowed = base.resolve()
    if not path.is_relative_to(allowed):
        raise ValueError(f"Nothing was written: the folder {str(target)!r} does not exist. Create it, or choose an existing folder inside {str(base)!r}.")
    missing = [p for p in (path, *path.parents) if not p.exists()]
    if len(missing) > 2 or (not missing and not path.is_dir()):
        raise ValueError(f"Nothing was written: the folder {str(target)!r} does not exist. Create it, or pass an existing folder "
                         f"or create up to two new levels inside {str(base)!r}.")
    created = _NewDirectory(path)
    try:
        for part in reversed(missing):
            if not part.parent.resolve(strict=True).is_relative_to(allowed):
                raise ValueError("The output folder changed during setup. No export was submitted.")
            try:
                part.mkdir()
            except FileExistsError:
                if not part.is_dir():
                    raise
            else:
                st = part.stat(follow_symlinks=False)
                created.owned.append((part, (st.st_dev, st.st_ino)))
        if not path.resolve(strict=True).is_relative_to(allowed) or not path.is_dir():
            raise ValueError("The requested export folder changed during setup. No export was submitted.")
    except Exception:
        _drop(created)
        raise
    return str(path), created if created.owned else None


def _range(v, s, start, end, start_seconds, length_seconds) -> tuple[float, float, dict]:
    notes: dict[str, str] = {}
    if isinstance(start,str) and not start.strip():
        start,notes["start"]=None,"empty start ignored"
    if isinstance(end,str) and not end.strip():
        end,notes["end"]=None,"empty end ignored"
    specs = [x for x in (start if start_seconds is None else None, end if length_seconds is None else None)
             if x is not None]
    values = iter(v._positions_seconds(s, s.project, specs, None)) if specs else iter(())
    begin = start_seconds if start_seconds is not None else next(values) if start is not None else None
    stop = next(values) if end is not None and length_seconds is None else None
    if begin is None and stop==0:
        notes["end"]=f"end {end!r} is the project start, so it gives no range"
        stop=None
    if begin is None and (stop is not None or length_seconds is not None):
        begin, notes["start"] = 0.0, "project start (bar 1): no start was given"
    if begin is not None:
        length = length_seconds if length_seconds is not None else None if stop is None else stop - begin
        if length is None:
            raise ValueError("Provide end (or length_seconds) alongside start.")
    else:
        state = s.ladder.read_transport()
        left, right = state.get("left_seconds"), state.get("right_seconds")
        if type(left) not in (int, float) or type(right) not in (int, float) or right <= left:
            raise ValueError("action='mixdown_start' needs a range: start+end (e.g. '1:1','9:1'; an end alone starts at "
                             "bar 1), or start_seconds+length_seconds; with neither, the Left/Right locators are used "
                             "(they are not set to a range now).")
        begin, length = float(left), float(right) - float(left)
        notes["range"] = f"Left/Right locators ({left:g}..{right:g} s): no range was given"
    if not length > 0:
        raise ValueError("Mixdown end must be strictly after start.")
    return float(begin), float(length), notes



class _ExportTargets(list):
    def __init__(self, rows, skipped, midi, missing=()):
        super().__init__(rows)
        self.notes={}
        if missing:
            self.notes["not_exported"]=list(missing)     # mixdown_channels.run puts it first
        if skipped:
            self.notes["non_audio_tracks"]=skipped
        if midi:
            self.notes.update(midi_instruments=midi,
                              midi_scope="Entire instrument output, including any other MIDI feeding it.")


def _sounding_channel(s, ref, rows):
    from .host16_p4 import midi
    route=midi(s,ref,"vst_instrument")
    current=route.get("current_destinations")
    if route.get("midi_output",{}).get("complete") is not True or not current:
        raise ValueError("The MIDI output is empty or incomplete. Name its instrument channel explicitly.")
    available={r["port_ref"]:r for r in route["available_destinations"]}
    hits=set()
    for edge in current:
        dest=available.get(edge["port_ref"])
        # _bound_ports marks the connection only after checking the same device, bus and port.
        if (not dest or edge.get("instrument_track_join_verified") is not True
                or not edge.get("instrument_track_id") or edge["instrument_track_id"]!=dest.get("instrument_track_id")
                or dest.get("destination_kind")!="instrument_slot_midi_input"):
            raise ValueError("MIDI output not bound to one instrument. Specify its mixer channel.")
        hits.add(s.project.id+"."+dest["instrument_channel_id"])
    if len(hits)!=1 or rows.get(next(iter(hits)),{}).get("role")!="Synth":
        raise ValueError("The MIDI output has no unique current instrument. Specify a mixer channel.")
    return rows[hits.pop()]


def _from_tracks(s, rows, packet, refs, labels, existing=None):
    from . import host16_reads as R, host16_p4 as p4, track_delete as tdel
    nodes=R._tracks({"nodes":packet.get("nodes") or packet.get("tree") or []})
    fixed={"MMarkerTrackEvent":"marker","MTempoTrackEvent":"tempo","MSignatureTrackEvent":"signature",
           "MChordTrackEvent":"chord","MTimeScaleTrack":"ruler","MFolderTrack":"folder"}
    # The 16 native_classes side table, not generic RVAs from 15, is the source of
    # class names on marker, ruler, chord, tempo and signature track events.
    classes={}
    def path(n):
        raw=n.get("event_path") if isinstance(n,dict) else None
        return tuple(raw) if isinstance(raw,list) and raw and all(type(i) is int and i>=0 for i in raw) else None
    for witness in packet.get("native_classes") or ():
        if path(witness):
            classes.setdefault(path(witness),[]).append(witness.get("class") if witness.get("opaque") is False else None)
    mapped=R._join_map(s.real,s.project,s.only) if len(refs)>1 else None
    output={} if existing is None else existing
    skipped,midi,missing=[],{},[]
    from .host16_features import stack_channel
    for ref in refs:
        node=nodes.get(ref)
        label=labels[ref]
        if node is None or mapped is not None and ref not in mapped:
            raise ValueError(f"Nothing was written: no confirmed mixer channel for track {label!r}.")
        kind=tdel.FAMILY_KIND.get(node.get("native_class_family")) or fixed.get(node.get("native_concrete_class"))
        witnesses=classes.get(path(node),[])
        if not kind and not node.get("native_class_family") and len(witnesses)==1:
            kind=fixed.get(witnesses[0])
        joined=mapped[ref] if mapped is not None else None
        if joined and (joined.get("conflict_id") or joined.get("unavailable") in R._JOIN_FAILURES):
            raise BridgeError("The track and channel identities conflict. Refresh mixer_read.",outcome="not_submitted")
        tid=f"{s.project.id}.{ref}"
        if kind in ("folder","marker","tempo","signature","chord","ruler") and joined and joined.get("channel_track_id"):
            raise BridgeError("Non-audio track has a conflicting mixer channel.",outcome="not_submitted")
        if kind not in ("folder","marker","tempo","signature","chord","ruler"):
            if mapped is None:
                joined=R._join(s.real,s.project,ref)
            ch=joined and not joined.get("unavailable") and rows.get(f"{s.project.id}.{joined.get('channel_track_id')}")
            if kind=="midi" and p4._midi_features(s).get("midi_instrument_bindings_v1") is True:
                if joined and joined.get("unavailable") not in (None,"no_supported_owner"):
                    raise ValueError(f"Nothing was written: no confirmed mixer channel for track {label!r}.")
                sound=_sounding_channel(s,ref,rows)
                if joined and joined.get("channel_track_id") and ch!=sound:
                    raise BridgeError("MIDI track owner and current instrument disagree.",outcome="not_submitted")
                ch=sound
                midi[tid]=ch.get("name") or ch["id"]
            if not ch:
                raise ValueError(f"Nothing was written: no confirmed mixer channel for track {label!r}. "
                                 "Pass channel=<mixer_read ID>. MIDI tracks sound through their instrument channel.")
            if ch["role"] not in ("VCAChannel","InputChannel"):
                output.setdefault(ch["id"],[]).append(label)
                continue
            kind=tdel.MIXER_CHANNEL_KIND[ch["role"]]
        if kind=="folder":
            group,sure=stack_channel(packet,ref)
            if group and sure:          # the parent of an Instrument Stack: its stem is the group track inside it
                joined=mapped.get(group) if mapped is not None else R._join(s.real,s.project,group)
                ch=joined and not joined.get("unavailable") and rows.get(f"{s.project.id}.{joined.get('channel_track_id')}")
                if ch and ch.get("role")=="GroupChannel":
                    output.setdefault(ch["id"],[]).append(label)
                    continue
            if not sure or group not in refs:
                missing.append(f"{R._name(node) or label!r} is a folder and was not exported. "
                               + (f"For the Stack output pass its group track {s.project.id}.{group}." if group and sure else
                                  "No confirmed Stack group link. Use mixer_read to choose the intended channel by ID."))
        skipped.append({"track_id":tid,"name":R._name(node),"kind":kind})
    if not output:
        raise ValueError(" ".join(["The selection has no audio channel to export. Use channels=[mixer name or ID, ...].",*missing]))
    return _ExportTargets([(rows[cid],names) for cid,names in output.items()],skipped,midi,missing)

def _complete_channels(s,mixer):
    """Use the first complete census. Never splice rows across two snapshots."""
    def usable(state,channels,frame):
        return (state.get("complete") is True and state.get("total_channels",len(channels))==len(channels)
                and not frame.get("unknown_class_nodes") and all(c.get("role") for c in channels))
    if usable(mixer.state,mixer.channels,getattr(mixer,"frame",{})):
        return mixer.channels
    from . import host16_reads as R, batch_scope
    if getattr(s,"real",None) is not None and getattr(s,"only",None) is not None:
        # Same owner checks as mixer_read, prefer the existing smaller no-sends overview frame.
        op=R.MIXER_OVERVIEW if R.MIXER_OVERVIEW in s.only.enabled else R.MIXER
        if op in s.only.enabled:
            with batch_scope.fresh_reads():
                frame,state=R._mixer_frame(s.real,s.project,s.only,op)
            if usable(state,state["channels"],frame):
                return state["channels"]
    raise BridgeError("Incomplete mixer list. Specify the output by channel name or ID, or list channels explicitly.",
                      outcome="not_submitted")


def _targets(v, s, channel, channels, track):
    """[(channel row, [names asked])] in the order asked."""
    from .. import facade16 as F16
    mixer = F16.session_mixer(s)
    # As on 15, retire temporary claims affected by a manual change we actually
    # saw here, even if the fader returns to its earlier value before restore.
    # The view starts with fresh_reads. Reuse this frame without another call.
    if getattr(getattr(v, "studio", None), "_mix_tickets", None):
        from .mixer_temporary import observe
        observe(v.studio, s.project, mixer.state, mixer.frame)
    rows = {c["id"]: c for c in mixer.channels}
    if channels == "selected" or track is not None:
        if track in rows:
            return [(rows[track], [track])]
        from . import host16_reads as R, host16_project as P
        if track is not None:
            packet = s.tree()
            refs = F16._track_refs(s, [track],tree=packet)
        else:
            # Project track selection, not the selected MIDI Parts, Solo,
            # monitor or a name match. Both protocols report the aggregate.
            packet = None
            if P.features(s.only).get("project_row_frame_v1") is True and R.TREE in s.only.enabled:
                from .host16_context import _selection
                packet = R.checked_tree(s.real.call(f"{R.TREE}:{s.project.wire}:with_selection=1"), s.project, s.only)
                _selection(s, s.project, packet)
            elif R.SELECTION in s.only.enabled:
                from .host16_track_view import _native_selection
                packet = _native_selection(s)
            if packet is None:
                packet = s.tree()
            refs = packet.get("selected_track_refs")
            if (packet.get("selected_set_complete") is not True or not isinstance(refs, list)
                    or packet.get("unknown_selection_track_refs")):
                raise ValueError("The Project track selection is incomplete. Specify channel IDs for the export.")
            if not refs:
                raise ValueError("No channels selected. Pass channels=[name or ID, ...] or select tracks in the Project window.")
        return _from_tracks(s,rows,packet,refs,{r:track or f"{s.project.id}.{r}" for r in refs})
    if channels == "all":
        from ..adapters.mixdown_channels import _AUDIO_ROLES
        return [(c, [c["id"]]) for c in _complete_channels(s,mixer) if c.get("role") in _AUDIO_ROLES]
    if channels is None and channel is None:
        outs = [c for c in _complete_channels(s,mixer) if c.get("role") == "OutputChannel"]
        if len(outs) != 1:
            raise ValueError("Specify channel (e.g. 'Stereo Out') for mixdown_start.")
        return [(outs[0], [outs[0]["id"]])]
    from ..adapters.mixdown_channels import exact_id
    from . import host16_reads as R
    merged: dict[str,list]={}
    wanted=channels if isinstance(channels,list) else [channels or channel]
    refs={}
    for name in wanted:
        if not isinstance(name,str) or not name.strip():
            raise ValueError("No channels selected. Pass channels=[name or ID, ...] or select tracks in the Project window.")
        exact_id(name,rows)
        ref=name.removeprefix(s.project.id+".")
        if channels is not None and ref!=name and R._HEX.fullmatch(ref):
            refs[ref]=name
        else:
            merged.setdefault(mixer.resolve(name),[]).append(name)
    if refs:
        result=_from_tracks(s,rows,s.tree(),list(refs),refs,merged)
        order={name:i for i,name in reversed(list(enumerate(wanted)))}
        for row,names in result:
            names.sort(key=order.get)
        result.sort(key=lambda pair:order[pair[1][0]])
        return result
    return [(rows[cid], names) for cid, names in merged.items()]


def _mixdown(v, *, status_token=None, directory, file_stem, sample_rate, bit_depth, channel, channels, start, end, start_seconds,
             length_seconds, auto_verify, project_id, expect_sound, track, render_type, checkpoint, channel_limit=None):
    from ..adapters import mixdown_channels as stems
    from ..adapters.export_guard import signal_report
    from ..adapters.export_ops import poll_audio_export_headless, start_audio_export_headless
    from ..adapters.mixdown_status import observing_export, remaining_window
    from ..facade import free_export_stem, renamed_output
    if sum(x is not None for x in (channels, channel, track)) > 1:
        raise ValueError("Choose channel, track or channels=[names or IDs, ...] for this mixdown.")
    if render_type is not None and render_type not in SIGNAL:
        raise ValueError("Choose a render_type from " + ", ".join(SIGNAL))
    end_by = stems.deadline() if channels is not None else None
    with v.mailbox.session() as s:
        project = s.project
        if project_id is not None and project.id != project_id:
            raise ValueError(f"Nothing was written: project_id {project_id!r} is not the active project ({project.id!r}). "
                             "Resume the export in its original project.")
        begin, length, notes = _range(v, s, start, end, start_seconds, length_seconds)
        targets = _targets(v, s, channel, channels, track)
        if not targets:
            raise ValueError("No channels selected. Pass channels=[name or ID, ...] or select tracks in the Project window.")
        for row, _ in targets:
            if not row.get("role"):
                raise _refuse(s, "audio_export_render(action='mixdown_start')",
                              f"the kind of channel {row['id']} is not readable, and the bridge checks it")
        defaults = {}
        folder, created = _folder(s, directory, "Mixdown")
        if directory is None:
            defaults["directory"] = folder

        def render(row, wanted, last):
            stem = free_export_stem(folder, wanted)
            path = SIGNAL.get(render_type) or ("complete_master_fx" if row["role"] == "OutputChannel" else "complete")
            # The 16 ladder dispatches on the underlying mailbox. The deadline
            # applies only to its start request, alongside its shorter reply budget.
            baselines = getattr(v.studio, "wav_baselines", None)
            target = Path(folder) / (stem + ".wav")
            waiting = baselines.awaiting(target) if baselines is not None else ()
            with (observing_export(v.studio, project.id, status_token) as token,
                  stems.budget(getattr(s, "real", s), end_by),
                  remaining_window(getattr(s, "real", s), project.id, token, not last) as window):
                out = start_audio_export_headless(
                    s, project, folder, stem, sample_rate, bit_depth, int(row["id"].rsplit("-", 1)[1]), str(row["role"]),
                    begin, length, checkpoint, status_token=token, signal_path=path, expect_sound=expect_sound)
            if window.requested:
                out["remaining_stop_requested"] = True
            read = out.get("signal_path") or {}
            if out.get("status") == "completed" and (read.get("applied") is not True or read.get("after", path) != path):
                out.update(incomplete_signal_path=True,
                           warning=f"Cubase did not confirm signal path {path!r} ({read.get('error')}).")
            if auto_verify and out.get("ok") is True and type(out.get("job_id")) is int:
                try:
                    out["verified_poll"] = poll_audio_export_headless(s, project, out["job_id"])
                except (BridgeError, MemoryError, OSError, ValueError, ModalDialogUp) as exc:
                    # This was a separate read. Never turn its refusal or memory
                    # pressure into a retry of a completed print.
                    if isinstance(exc, ModalDialogUp):
                        out.update(busy=True, reason="modal_dialog_open", dialogs=exc.names,
                                   collaboration={"pause": True, "reasons": ["modal_dialog_open"]})
                    low = isinstance(exc, MemoryError) or isinstance(exc.__cause__, MemoryError)
                    out["verified_poll_error"] = "insufficient_memory" if low else str(exc)
                    if out.get("status") == "completed":
                        out["automatic_retry_allowed"] = False
            if (renamed := renamed_output(folder, wanted, stem)):
                out["renamed_output"] = renamed
            if channels is not None or auto_verify:
                stems.verify(out, row, target, auto_verify)
            # A contradictory poll must not attribute another job's WAV to
            # this channel. Preserve the native status and both observations.
            if {"target_changed", "job_changed", "channel_serial_changed", "channel_kind_changed"}.intersection(
                    out.get("verification_issues", ())):
                out.update(signal_check="target_unconfirmed", automatic_retry_allowed=False)
            else:
                signal_report(out, expect_sound, expected_path=str(target))
            if waiting:
                baselines.observe_export(waiting, target, project.id, out)
            if notes:
                out["range_defaults"] = notes
            if render_type is not None:
                out["requested_render_type"] = render_type
            return out
        out = None
        try:
            if channels is not None:
                first = True

                def one(row, stem, last):
                    nonlocal first
                    try:
                        return render(row, stem, last)
                    except BridgeError:
                        if first and s.turn.refusal is not None and not s.turn.mutated:
                            raise _Named(s.turn.refusal)     # nothing ran: one refusal, not a list of them
                        raise
                    finally:
                        first = False
                out = stems.run(targets, getattr(targets,"notes",{}), one, end_by, dict(
                    action="mixdown_start", project_id=project.id, directory=folder, file_stem=file_stem,
                    sample_rate=sample_rate, bit_depth=bit_depth, start_seconds=begin, length_seconds=length,
                    auto_verify=auto_verify, expect_sound=expect_sound, render_type=render_type, channel_limit=channel_limit))
            else:
                row = targets[0][0]
                if not file_stem:
                    file_stem = stems._stem(None, row)
                    defaults["file_stem"] = file_stem
                out = render(row, file_stem, True)
                out.update(channel_id=row["id"], channel_name=row.get("name"), **getattr(targets,"notes",{}))
        except _Named as exc:
            raise exc.refusal from None
        finally:
            # An export that runs, or whose outcome is unknown, still needs its folder: Cubase has perhaps not made the file yet.
            if (created and not _unsettled(s, out) and not (out is None and s.turn.mutated)
                    and not (out is not None and (out.get("status") == "completed" or any(Path(folder).iterdir())))):
                _drop(created)
                created = None
        if created:
            out["created_directory"] = str(created)
        if defaults:
            out["defaults_used"] = defaults
        return out


def _unsettled(s, out) -> bool:
    """Cubase may still write into the folder: a write of this call is unconfirmed, or a reply (or one of its items) says so."""
    if s is not None and s.turn.uncertain_write is not None:
        return True
    error = sys.exc_info()[1]
    if isinstance(error, BridgeError) and error.outcome == "unknown":
        return True

    def open_(x):
        if isinstance(x, dict):
            return (x.get("status") in ("running", "finishing", "unknown") or x.get("outcome") == "unknown"
                    or x.get("result_unknown") is True or any(map(open_, x.values())))
        return isinstance(x, list) and any(map(open_, x))
    return open_(out)


class _Named(Exception):
    def __init__(self, refusal):
        super().__init__(str(refusal))
        self.refusal = refusal


_WHOLE = ("Cubase's Render in Place renders all source events at 32-bit float with Cubase filenames. For a range, file_stem or other format use "
          "action='mixdown_start' with track, start, end and bit_depth, then audio_import.")


def _not_used(**given) -> dict:
    """What the caller named and this route does not take (24 is the tool's default bit depth)."""
    return {k: v for k, v in given.items() if v is not None and not (k == "bit_depth" and str(v) == "24")}


# ---- a track without audio events: 15's print sequence (facade.py _print_instrument_track) with the tools of 16
class PrintSource:
    """One look at the project before the sequence starts: the channel the track sounds through and where its notes are."""

    def __init__(self, v, s, tree, ref, node, asked) -> None:
        from . import host16_audio_edit as E
        from .host16_features import stack_table
        edit = E.EDITS[E.IMPORT]
        E.require(s, "audio_export_render(action='render_in_place')", E.IMPORT, edit.retain, edit.undo, edit.acknowledge, "create_tracks")
        pid = s.project.id
        self.project_id, self.track_id = pid, f"{pid}.{ref}"
        self.family, self.name = node.get("native_class_family"), node.get("name") or asked
        self.stack = next((x for x in stack_table(tree, pid) or ()
                           if self.track_id in (x["track_id"], x["midi_track_id"], x.get("group_track_id"))), None)
        # A single layer: its own Parts are muted, the notes of the Stack's MIDI track go on playing it.
        self.layer_of = next((x for x in stack_table(tree, pid) or () if self.stack is None
                              and self.track_id in [y["track_id"] for y in x["layers"]]), None)
        self.sources = [self.track_id]
        channel_of = self.track_id
        if self.stack is not None:
            # Notes on the MIDI track play every layer, a layer's own Parts play that layer: all of them are in the print.
            self.sources = list(dict.fromkeys(t for t in (self.stack["midi_track_id"],
                                                          *(x["track_id"] for x in self.stack["layers"])) if t))
            channel_of = self.stack.get("group_track_id") or self.track_id
            self.name = self.stack["name"] or self.name
        targets = _targets(v, s, None, None, channel_of)
        if len(targets) != 1:
            raise ValueError(f"Nothing was written: no confirmed mixer channel for track {asked!r}.")
        self.channel = targets[0][0]
        self.notes = {k: v for k, v in (getattr(targets, "notes", None) or {}).items() if k in ("midi_instruments", "midi_scope")}
        # A MIDI track shares its instrument with other tracks: only its notes are muted, never that channel.
        self.shared_channel = self.stack is None and self.family == "native_midi_track_event"
        self.names = [n["name"] for n in tree.get("nodes") or () if isinstance(n, dict) and isinstance(n.get("name"), str)]
        from ..facade16_audio import _Held
        outer, v.mailbox = v.mailbox, _Held(v.mailbox, s)       # 15's reader opens a session of its own: join this one
        try:
            self.audio_rate = v._project_audio_folder_rate()
        finally:
            v.mailbox = outer
        self.directory, self.created, self.start_seconds, self.ticks = None, None, None, None

    @staticmethod
    def _seconds(x):
        from ..musical_notation import _SEC_STR_RE
        return bool(_SEC_STR_RE.fullmatch(x)) if isinstance(x, str) else (
            "project_seconds" in x if isinstance(x, dict) else hasattr(x, "project_seconds"))

    def range_in_ticks(self, v, s, start, end, start_seconds, length_seconds):
        """The Part and note reads take bars and ticks only. A range given in seconds goes to them in ticks."""
        from ..adapters.tempo_ops import read_grid_and_tempo
        given = [x for x in (start if start_seconds is None else None, end if length_seconds is None else None) if x is not None]
        if start_seconds is None and length_seconds is None and not any(PrintSource._seconds(x) for x in given):
            return
        if (start is None and start_seconds is None) or (end is None and length_seconds is None):
            return
        begin, length, _ = _range(v, s, start, end, start_seconds, length_seconds)
        tempo = read_grid_and_tempo(s, s.project)[1]
        if tempo is not None:
            from ..musical_notation import tick_literal
            self.ticks = tuple(tick_literal(tempo.seconds_to_tick(x)) for x in (begin, begin + length))


# How long one call waits for its exports, all sample rate trials together. The client gives a tool call 300 s
# (adapters/mixdown_channels.py deadline): 30 s of it are kept for the reply, as there, and 30 s for putting the channel back,
# the track and the import. In a cubase_batch, whose other steps use the same 300 s, a minute.
WAIT_SECONDS, WAIT_SECONDS_BATCH = RUNNING_REQUEST_CAP_SECONDS - 60.0, 60.0


from contextvars import ContextVar

_print_control = ContextVar("cubase16_print_control", default=None)


def _scoped_print_call(scope, call):
    token = _print_control.set(scope)
    try:
        return call()
    finally:
        _print_control.reset(token)


_LOOK = {"export": "Poll job_id with audio_export_render(action='mixdown_poll') if the reply has one, or read action='mixdown_status', first.",
         "dry_print": "Read the channel first: mixer_read, plugins_read_slots, channel_strip_read. project_history does not show these controls.",
         "mute_source": "Read the channel first: mixer_read. project_history does not show its mute."}


def _why(reply) -> str:
    return str(reply.get("error") or reply.get("message") or reply.get("reason") or reply.get("status"))


class _Print16:
    """The studio as 15's sequence sees it. A Stack's folder, MIDI track and group track share one name, so names go out as IDs.
    A definite refusal becomes the step's result. After an unknown result nothing more is sent, also nothing that would put a value back."""

    def __init__(self, studio, source, render_type) -> None:
        from .host16_session import bound_studio
        # Running exports are listed under the shared studio. Every other step is bound to the original project.
        self._export = studio.audio_export_render
        self._studio, self._source, self._render_type = bound_studio(studio, source.project_id), source, render_type
        self.export_refusal = None
        self.problems, self.muted, self.stopped = [], [], None
        self.new_track, self.wav, self.export_open = None, None, False
        self.halted, self.dialogs, self.running, self.event, self.start = None, [], None, None, None
        # One record for all sample rate trials: `open` is changed now, `ever` was changed at some time.
        self.open, self.ever, self.errors, self.moved = [], [], [], []
        self.level, self.fader_from, self.dry_report, self.rate_refused = None, None, None, False
        self.first_level, self.not_compared, self.modal = None, False, False
        self.automation, self.signal, self.files = {}, {}, []
        self.event_id = self.until = self.after_raw = self.level_raw = None
        self.slot_pins = {}
        self.preserved_level = self.unverified_base = self.initial_raw = None
        self.mute_changed = False

    def __getattr__(self, name):
        import types
        if name in ("_mute_source_notes", "_parts_overlapping", "_midi_parts_in_range", "_midi_parts_span"):
            return types.MethodType(getattr(type(self._studio), name), self)
        return getattr(self._studio, name)

    def _stop(self, step, reply, error=None):
        keep = ("failed_request_id", "pending_receipt", "pending_batch", "receipt_pending",
                "uncertain_operation", "execution_status", "job_id", "status_token", "host_exited")
        self.stopped = {"step": step, "error": str(error or reply.get("error") or reply.get("status")),
                        **{k: reply[k] for k in keep if reply.get(k) is not None}}
        rid = reply.get("failed_request_id") or reply.get("request_id")
        if rid is not None:
            self.stopped["request_id"] = str(rid)
        if step == "export" and reply.get("target_path"):
            self.stopped["possible_file"] = reply["target_path"]

    def _dialog(self, exc):
        self.halted, self.dialogs, self.modal = str(exc), list(exc.names), True

    @property
    def touched(self):
        return bool(self.ever or self.open or self.fader_from is not None or self.wav or self.new_track)

    def _send(self, step, call, *, quiet=False, read=False):
        """One tool call. quiet: the caller reports a refusal in its own place. read: inspection only.
        `sent` in a reply of this method: False = certainly not written."""
        from .aci_errors import receipt
        from .prewrite_refusals import current_tool_writes
        if self.stopped is not None:
            return {"status": "not_run", "sent": False, "error": f"Not sent: the result of {self.stopped['step']} is unknown."}
        if self.halted is not None:
            return {"status": "not_run", "sent": False, "error": f"Not sent. {self.halted}"}
        ledger = current_tool_writes()
        before = None if ledger is None else len(ledger)
        try:
            got = call()
        except (BridgeError, ValueError, ModalDialogUp) as exc:
            if isinstance(exc, ModalDialogUp):
                self._dialog(exc)               # refused before it ran: nothing new is begun, the user answers the dialog
            if getattr(exc, "outcome", None) == "unknown" or getattr(exc, "pending_batch", None):
                rid = getattr(exc, "request_id", None)
                self._stop(step, {"request_id": str(rid) if rid is not None else None, "pending_batch": getattr(exc, "pending_batch", None)}, exc)
            elif not quiet:
                self.problems.append({"step": step, "error": str(exc)})
                if step == "export":
                    # Raised at the end if nothing was written, else part of the reply (_finish_print).
                    self.export_refusal = exc
            return {"status": "incomplete", "sent": None if self.stopped is not None else False, "error": str(exc)}
        except Exception as exc:        # noqa: BLE001 - a cancel is no Exception and goes on up
            # The mailbox turns its own file errors into a BridgeError. This one comes from other work of the step.
            error = str(exc) if isinstance(exc, OSError) else f"{type(exc).__name__}: {exc}"
            if before is not None and len(ledger) == before:        # nothing was sent to Cubase
                if not quiet:
                    self.problems.append({"step": step, "error": error})
                    if step == "export" and self.new_track is None:
                        self.export_refusal = exc
                return {"status": "incomplete", "sent": False, "error": error}
            if not read:
                self._stop(step, {}, error)
            return {"status": "incomplete", "sent": None, "error": error}
        if not isinstance(got, dict):
            got = {"error": "No usable reply arrived.", "result_unknown": True}
        if got.get("deferred_by_user_activity") is True:
            self.halted = str(got.get("error") or got.get("reason") or "The user is working in Cubase.")
        elif step != "export" and (got.get("modal_dialog_open") is True or got.get("reason") == "modal_dialog_open"):
            # Some tools answer a dialog with a reply instead of an exception. The export says it in _wait.
            self.halted, self.modal = str(got.get("error") or "A dialog is open in Cubase."), True
            self.dialogs = list(got.get("dialogs") or ())
        risk = receipt(got)
        if risk.hold or (step == "export" and _unsettled(None, got)):
            self._stop(step, got)
            # 15 continues from status alone. A contradictory success cannot authorize another step.
            return {**got, "status": "incomplete"}
        return got

    def _track_names(self):
        return self._source.names

    def _project_audio_folder_rate(self):
        return self._source.audio_rate

    def _render_part_pages(self, track, *, with_grid):
        for source in self._source.sources:
            yield from type(self._studio)._render_part_pages(self._studio, source, with_grid=with_grid)

    def _parts_overlapping(self, track, start, end):
        return type(self._studio)._parts_overlapping(self, track, *(self._source.ticks or (start, end)))

    def _mute_source_notes(self, track, start, end, checkpoint):
        try:
            if not self._source.ticks and (PrintSource._seconds(start) or PrintSource._seconds(end)):
                return {"status":"incomplete", "range_unavailable":True, "muted_notes":0,
                        "error":"The seconds range could not be mapped to source notes. The channel mute was left unchanged."}
            return type(self._studio)._mute_source_notes(self, track, *(self._source.ticks or (start, end)), checkpoint)
        except ModalDialogUp as exc:        # a read of the source's Parts or notes
            self._dialog(exc)
            return {"status": "incomplete", "error": str(exc)}

    def _midi_parts_in_range(self, *args):
        try:
            return type(self._studio)._midi_parts_in_range(self, *args)
        except ModalDialogUp as exc:
            self._dialog(exc)
            return None

    def audio_export_render(self, action, *, channel=None, _signal_path=None, **kw):
        if self.stopped is not None:
            return {"status": "not_run"}
        self.start, self.end = kw.get("start"), kw.get("end")
        self.export_open = True
        checkpoint = kw.get("checkpoint")

        def start():
            from .prewrite_refusals import current_tool_writes
            ledger = current_tool_writes()
            before = len(ledger) if ledger is not None else None
            cancelled_at_stage = False

            def staged():
                # Only the start's checkpoint. MailboxSession checks it before publishing.
                nonlocal cancelled_at_stage
                try:
                    return checkpoint()
                except BaseException:
                    cancelled_at_stage = True
                    raise

            if checkpoint is not None:
                kw["checkpoint"] = staged
            try:
                return self._export(action, channel=self._source.channel["id"], render_type=self._render_type,
                                    project_id=self._source.project_id, **kw)
            except BaseException as exc:
                no_send = ((ledger is not None and current_tool_writes() is ledger and len(ledger) == before)
                           or (ledger is None and cancelled_at_stage))
                if no_send and getattr(exc, "outcome", None) != "unknown" and not getattr(exc, "pending_batch", None):
                    self.export_open = False
                raise

        got = self._send("export", lambda: self._wait(start(), checkpoint))
        self.export_open = self.stopped is not None
        if self.stopped is None and got.get("status") == "completed":
            self.wav, self.rate_refused, self.signal = got.get("target_path"), False, got
            self.files.append(self.wav)
        return got

    def _wait(self, got, checkpoint):
        """A running start is observed only by its original archive request.
        Outside this call a mixdown_poll remains a read, never a way to
        repeat or silently finish a sequence of edits in a new context."""
        if not isinstance(got, dict) or got.get("status") != "running":
            return got
        from ..adapters.export_ops import PENDING_EXPORTS
        from .cooperation import current
        job = got.get("job_id")
        first, self.export_open = got, True
        known = PENDING_EXPORTS.get(job) if type(job) is int else None
        if not known or known.project_id != self._source.project_id or not known.target_path or known.target_path != got.get("target_path"):
            return {**got, "status":"unknown", "error":"The running export identity could not be confirmed."}
        while time.monotonic() < self.until and got.get("reason") != "modal_dialog_open":
            if PENDING_EXPORTS.get(job) is not known:
                return {**first, "status":"unknown", "error":"The pending export has changed."}
            if checkpoint is not None and not self.open:
                checkpoint()
            time.sleep(min(0.5, max(0.0, self.until - time.monotonic())))
            try:
                later = self._export("mixdown_poll", job_id=job)
            except Exception as exc:
                got = {**first, "poll_error":str(exc) or type(exc).__name__}
                if PENDING_EXPORTS.get(job) is not known:
                    return {**got, "status":"unknown"}
                break
            if later.get("host_exited") is True:
                return later
            if later.get("terminal") is True:
                if (later.get("start_request_job_id") != job or later.get("target_path") not in (None, known.target_path)
                        or later.get("status") == "completed" and later.get("target_path") != known.target_path):
                    return {**first, "status":"unknown", "error":"The terminal export receipt did not match its start."}
                turn = current()
                if turn is not None and turn.unknown and turn.unknown_request == str(job):
                    turn.unknown, turn.unknown_request = False, None
                self.export_open = False
                return later
            got = {**first, **later, "job_id":job}
            if got.get("status") == "unknown":
                break
        self.running = {**got, "status":"running", "terminal":False}
        return self.running

    def tracks_create(self, tracks, **kw):
        project = self._source.project_id
        made = self._send("tracks_create", lambda: self._studio.tracks_create(tracks, project_id=project, **kw))
        if made.get("status") == "applied":
            from .host16_session import created_track_id
            tid = created_track_id(made, project)
            if tid is None or tid.rpartition(".")[0] != project or not tid.rpartition(".")[2].strip():
                batches = made.get("batches") or []
                info = batches[0] if len(batches) == 1 and isinstance(batches[0], dict) else {}
                self._stop("tracks_create", {**info, **made, "error": "The new track ID or project could not be confirmed."})
                return {**made, "status": "incomplete"}
            self.new_track = tid
        return made

    def audio_import(self, *, track, **kw):
        # The name in 15's sequence must never take the place of a missing or stale ID.
        got = self._send("audio_import", lambda: self._studio.audio_import(track=self.new_track, **kw))
        if self.stopped is not None and "sample_rate_differs" in str(got.get("error")):
            got = {**got, "error": "The import receipt is unresolved. Do not retry."}
        self.event_id = got.get("event_id") or self.event_id
        if got.get("status") in ("imported", "applied"):
            self.event = got.get("event_id") or True
        elif "sample_rate_differs" in str(got.get("error")):
            self.rate_refused = True            # this file cannot be imported here: no text may advise it
        return got

    def midi_edit_notes(self, edits, *, part, checkpoint=None):
        done = self._send("mute_notes", lambda: self._studio.midi_edit_notes(edits, part=part, checkpoint=checkpoint))
        if done.get("status") in ("applied", "no_change"):
            self.muted.append({"part_id": part, "note_ids": [e.id for e in edits]})
        return done

    def mixer_edit(self, edits, checkpoint=None):
        if self._source.shared_channel:
            return {"status": "not_run"}
        for edit in edits:
            edit.channel = self._source.channel["id"]
        got = self._send("mute_source", lambda: self._studio.mixer_edit(edits, checkpoint=checkpoint))
        self.mute_changed = got.get("status") == "applied" and any(
            x.get("channel_id") == self._source.channel["id"] and x.get("field") == "mute"
            and x.get("before") in (False, 0) and x.get("after") in (True, 1) for x in got.get("changed") or ())
        return got

    def _bypass(self, section, index, on, checkpoint):
        cid = self._source.channel["id"]
        key = section, index
        pin = self.slot_pins.get(key)
        send = lambda: self._studio.plugin_slot_control("set_bypass", cid, index, section=section,
                                                        bypassed=on, checkpoint=checkpoint)
        return self._send("dry_print", lambda: _scoped_print_call((cid,section,index,pin), send) if pin else send(),
                          quiet=True)

    def _read_level(self):
        """The fader now: dB, "negative_infinity", or None when it could not be read."""
        cid = self._source.channel["id"]
        try:
            rows = self._studio.mixer_read(cid, fields=["volume_db"]).get("channels") or ()
        except ModalDialogUp as exc:
            self._dialog(exc)
            return None
        except Exception:       # noqa: BLE001 - whatever stopped the read, the level is not known
            return None
        row = next((r for r in rows if r.get("id") == cid), {})
        self.level_raw = row.get("volume_normalized")
        return row.get("volume_db")

    def _fader(self, level, checkpoint, *, back=False):
        from ..facade import AgentMixerEditInput
        cid = self._source.channel["id"]
        send = lambda: self._studio.mixer_edit([AgentMixerEditInput(channel=cid, volume_db=float(level))], checkpoint=checkpoint)
        pin = self.after_raw if back else self.level_raw
        scope = (cid, "volume_db", pin, "print_restore" if back else "print_prepare")
        got = self._send("dry_print", lambda: _scoped_print_call(scope, send), quiet=True)
        if not back:
            row = next((x for x in got.get("changed") or ()
                        if x.get("channel_id") == cid and x.get("field") == "volume_db"), {})
            self.after_raw = row.get("after_raw")
            if got.get("print_level_preserved") is True and got.get("submitted") is False:
                self.preserved_level = got["volume_modulation"]
            # A route could have changed during the gesture. A live sample
            # cannot supply a base level for an inverse in that case either.
            if row.get("volume_modulation") and row["volume_modulation"].get("base_value_observed") is not True:
                self.unverified_base = row["volume_modulation"]
        self.automation.update({k: got[k] for k in ("automation_write_on", "automation_may_be_written", "write_channels", "automation_note") if got.get(k)})
        return got

    def _dry_print_prepare(self, channel, checkpoint):
        """As on 15: active inserts and Channel Strip modules off and the fader at 0 dB for the export.
        What an earlier sample rate trial could not put back is in `open` still and is tried again after this one."""
        made = {"channel": channel, "channel_id": self._source.channel["id"], "bypassed": self.ever, "fader_from_db": self.fader_from,
                "errors": self.errors}
        if self.stopped is not None or self.halted is not None:
            return made
        try:
            self._switch_off(made, checkpoint)
        except BaseException:           # a cancel, too: 15's sequence puts back only what comes after this call
            self._put_back(made)
            raise
        made["fader_from_db"] = self.fader_from
        return made

    def _change(self, item, call):
        """`item` is in the record before its write is sent. Only a definite refusal takes it out again."""
        fresh = item not in self.open
        if fresh:
            self.open.append(item)
        done = call()
        if done.get("status") == "no_change" and fresh:
            self.open.remove(item)
            return False, done
        if done.get("status") in ("applied", "no_change"):
            return True, done
        if fresh and self.stopped is None and (done.get("sent") is False or done.get("failed_outcome") == "not_submitted" or done.get("outcome") == "not_submitted"
                                               or done.get("status") in ("refused", "not_run", "not_submitted")):
            self.open.remove(item)
        return False, done

    def _switch_off(self, made, checkpoint):
        cid, errors = made["channel_id"], self.errors
        read = self._send("dry_print", lambda: self._studio.plugins_read_slots(channel=cid, kind="inserts"), quiet=True, read=True)
        if read.get("error"):
            errors.append(f"insert read: {read['error']}")
        rows = ((read.get("inserts") or {}).get("channels") or [{}])[0].get("slots") or []
        slots = [("Inserts", r.get("slot_index")) for r in rows if r.get("state") in ("occupied", "loaded")]
        strip = self._send("dry_print", lambda: self._studio.channel_strip_read(cid), quiet=True, read=True)
        if strip.get("error"):
            errors.append(f"Channel Strip read: {strip['error']}")
        for m in strip.get("modules") or ():
            if m.get("status") == "unavailable":
                errors.append(f"Strips {m['slot_index']}: {m.get('why')}")
            elif m.get("child_count"):
                slots.append(("Strips", m["slot_index"]))
        for section, index in slots:
            now = self._send("dry_print", lambda: self._studio.plugin_slot_control("inspect_controls", cid, index, section=section), quiet=True, read=True)
            if now.get("bypassed") is True:
                continue
            if now.get("bypassed") is not False:
                errors.append(f"{section} {index}: bypass state not read ({now.get('error') or now.get('bypass_why')})")
                continue
            if now.get("slot_identity_verified") is True:
                from .host16_slot_control import _FIELDS
                self.slot_pins.setdefault((section,index), {k: now.get(k) for k in _FIELDS})
            item = {"section": section, "slot_index": index}
            changed, done = self._change(item, lambda: self._bypass(section, index, True, checkpoint))
            if self.stopped is not None:
                return
            if changed:
                if item not in self.ever:
                    self.ever.append(item)
            elif done.get("status") != "no_change":
                errors.append(f"{section} {index}: {_why(done)}")
        if self.stopped is not None:
            return
        level = self.level = self._read_level()             # as 15: read right before it is moved
        if level == "negative_infinity" or type(level) in (int, float) and level < -60:
            # mixer_edit sets -60 dB and up (core/lenient.py LEVEL_RANGES): from below, the fader could not go back to where it stood.
            errors.append("fader: it stands below -60 dB and could not be put back there, so it was left as it is")
        elif type(level) not in (int, float):
            errors.append("fader: its level was not read, so it was left as it is")
        elif abs(level) > 1e-3 and not self.moved and self.unverified_base is None:
            self.preserved_level, self.initial_raw = None, self.level_raw
            for old in [x for x in self.open if "fader_db" in x]:       # a trial before left it at 0 and something else moved it since
                self.open.remove(old)
            if self.first_level is None:
                self.first_level = level
            changed, done = self._change({"fader_db": level}, lambda: self._fader(0.0, checkpoint))
            if changed and self.fader_from is None:
                self.fader_from = level
            elif not changed and self.preserved_level is None and self.stopped is None and done.get("status") != "no_change":
                errors.append(f"fader to 0 dB: {_why(done)}")

    def _dry_print_restore(self, made, checkpoint):
        return self._put_back(made)

    def _put_back(self, made):
        """Puts back what the print changed. What is not confirmed as back is listed with the call that sets it, whatever ends this.
        Without a checkpoint: a cancelled print still gives the user's settings back."""
        cid, errors = made["channel_id"], []
        try:
            for item in sorted(reversed(self.open), key=lambda x: "fader_db" in x):
                if self.stopped is not None or self.halted is not None or self.export_open:        # never into a running export
                    break
                try:
                    self._one_back(item, errors)
                except Exception as exc:        # noqa: BLE001 - the others are still tried, this one stays listed
                    errors.append(f"{item}: {exc}")
        finally:
            left = [{"tool": "mixer_edit", "args": {"edits": [{"channel": cid, "volume_db": x["fader_db"]}]}} if "fader_db" in x else
                    {"tool": "plugin_slot_control", "args": {"action": "set_bypass", "channel": cid, **x, "bypassed": False}}
                    for x in sorted(reversed(self.open), key=lambda x: "fader_db" in x)]
            out = {"restored": not left and not self.moved and self.unverified_base is None,
                   "errors": errors, **self.automation}
            if self.preserved_level is not None:
                out.update(volume_modulation=self.preserved_level, fader_left_untouched=True, normalized_to_0_db=False)
            if self.unverified_base is not None:
                out.update(volume_modulation=self.unverified_base, fader_base_unverified=True)
            if self.moved:
                out["changed_meanwhile"] = self.moved
            if self.not_compared:
                out["level_not_compared"] = "The fader's level could not be read after the print, so a change made meanwhile could not be seen."
            if left:
                for call in left:
                    args = call["args"]
                    if call["tool"] == "plugin_slot_control":
                        pin = self.slot_pins.get((args["section"], args["slot_index"]))
                        if pin:
                            call["compare_first"] = pin
                    elif self.after_raw is not None:
                        call["compare_first"] = {"volume_normalized": self.after_raw}
                out.update(put_back=left, note=("Send these only after the export has ended. " if self.export_open else "")
                           + "Not confirmed as put back. Check the original channel and slot instance before acting. Never change a replacement."
                           + (" Compare the original raw level before any mixer edit. Do not overwrite a moved fader."
                              if left[-1]["tool"] == "mixer_edit" else ""))
            self.dry_report = {"bypassed_for_print": self.ever, "fader_from_db": self.fader_from,
                               **({"prepare_errors": self.errors} if self.errors else {}), **out}
        return out

    def _one_back(self, item, errors):
        if "fader_db" in item:
            if self.unverified_base is not None:
                self.open.remove(item)  # no inverse from an instantaneous reading
                errors.append("The fader was modulated during the write. Check its base in Cubase before any further change.")
                return
            from .mixer_write import _same_raw
            now = self._read_level()
            if type(now) not in (int,float) and now != "negative_infinity":
                self.not_compared = True
                errors.append("The current fader was not read. No level was restored.")
                return
            if self.after_raw is not None and self.level_raw is None:
                self.not_compared = True
                errors.append("The fader's raw position is unavailable. No level was restored.")
                return
            same = (_same_raw(self.level_raw, self.after_raw) if self.after_raw is not None else now == 0.0)
            if not same:
                if now != item["fader_db"] or (self.initial_raw is not None
                                               and not _same_raw(self.level_raw, self.initial_raw)):
                    self.moved = [{"control": "volume_db", "now": now, "before_the_print": self.first_level}]
                self.open.remove(item)
                return
        done = (self._fader(item["fader_db"], None, back=True) if "fader_db" in item
                else self._bypass(item["section"], item["slot_index"], False, None))
        if self.stopped is not None or done.get("status") not in ("applied", "no_change"):
            errors.append(f"{item}: {_why(done)}")
        else:
            self.open.remove(item)


def _dry_note(host, dry) -> str:
    level = host.level
    fader = (f"the fader went from {dry['fader_from_db']} dB to 0 dB" if dry.get("fader_from_db") is not None
             else "the fader stands below -60 dB and was left there" if level == "negative_infinity" or type(level) in (int, float) and level < -60
             else "the fader level was not read, so it was left" if type(level) not in (int, float)
             else "the fader was already at 0 dB" if abs(level) <= 1e-3 else "the fader was not changed")
    rows = dry.get("bypassed_for_print") or ()
    text = f"dry: {len(rows)} active insert(s) and Channel Strip module(s) bypassed, {fader} for the print"
    if dry.get("fader_left_untouched"):
        text += ". Active volume modulation was preserved. No normalization to 0 dB."
    text += (". See steps.dry_print.put_back." if dry.get("put_back") else
             " Previous fader position not confirmed." if not dry.get("restored") else " All changed controls put back.")
    for x in host.moved:
        text += (f" The fader changed during the print and stays at {x['now']} dB "
                 f"(before the print: {x['before_the_print']} dB).")
    if dry.get("prepare_errors"):
        text += " Some of it could not be switched: see steps.dry_print.prepare_errors."
    if host._source.stack is not None:
        text += " The layers' own inserts, Channel Strips and faders are in the print."
    return text


def _finish_print(host, out) -> None:
    """15's reply, corrected where a step went differently than its fixed texts say."""
    source, steps, warnings = host._source, out["steps"], [out["warning"]] if out.get("warning") else []
    notes, channel, dry = (steps.get(k) for k in ("mute_source_notes", "mute_source_channel", "dry_print"))
    if notes:
        if notes.get("status") == "applied":
            notes["undo_with"] = ("The undo of this reply while it is the latest step. Later: midi_read_notes(part=part_id, include_mute=true), "
                                  "then midi_edit_notes(edits=[{id, muted:false}, ...]).")
        elif host.muted:
            notes.update(already_muted=host.muted, undo_with="midi_edit_notes(part=part_id, edits=[{id, muted:false}, ...]) for already_muted")
    if channel:
        why, none = notes.get("reason") or notes.get("error"), bool(notes.get("reason"))
        channel["channel"] = source.channel["id"]
        some = " Some notes are muted as well: see steps.mute_source_notes.already_muted." if host.muted else ""
        if channel.get("status") in ("applied", "no_change"):
            channel["meaning"] = f"The source notes were not all muted ({why}). The source channel was muted instead.{some}"
        elif host.stopped is not None:
            channel["meaning"] = "Not sent, or its result is unknown."
        else:
            shared = " Its instrument channel is shared with other MIDI tracks and was left on." if source.shared_channel else " Its channel was not muted either."
            channel["meaning"] = (f"Nothing to mute ({why})." if none else f"The source keeps sounding together with the print: its notes were not all muted ({why}).") + shared + some
            if not none:
                warnings.append(channel["meaning"])
    if dry:
        if "render_type_note" in out:
            out["render_type_note"] = _dry_note(host, dry)
        if host.automation.get("automation_note"):
            warnings.append(str(host.automation["automation_note"]))
        if dry.get("fader_left_untouched"):
            warnings.append("Dry print kept the modulated fader. The level was not normalized to 0 dB.")
        if dry.get("put_back"):
            warnings.append("The channel's settings are not all back: see steps.dry_print.put_back.")
        if host.moved:
            warnings.append("The fader reading changed. It was left untouched and its base was not verified.")
        if dry.get("fader_base_unverified"):
            warnings.append("The fader was modulated during the write. Check the channel's base fader in Cubase.")
            if out.get("status") == "applied":
                out.update(status="incomplete", do_not_replay=True, automatic_retry_allowed=False,
                           error="The audio was printed, but the base fader was not confirmed. Do not print again.")
    if source.layer_of is not None:
        out["layer_note"] = (f"This is one layer of the Stack {source.layer_of['track_id']}. Notes on the Stack's MIDI track "
                             f"{source.layer_of['midi_track_id']} still play it, together with the print.")
    if out.get("render_type") in ("complete_signal_path", "complete_signal_path_master_fx"):
        # 15's sentence ("the same as channel_settings") was measured on Cubase 15 only.
        out["render_type_note"] = f"render_type={out['render_type']!r}: what its file contains is not yet verified on a live Cubase 16."
    if host.signal.get("incomplete_signal_path"):
        out.update(incomplete_signal_path=True, requested_signal_path=SIGNAL.get(host._render_type), signal_path=None)
        warnings.append(str(host.signal.get("warning") or "Cubase did not confirm the requested signal path."))
    if host.problems:
        if host.touched:                # a refusal speaks of its own step only
            for x in (*host.problems, out.get("render")):
                if isinstance(x, dict) and isinstance(x.get("error"), str):
                    x["error"] = x["error"].replace("Nothing was changed in Cubase. ", "").replace(" Nothing was changed in Cubase.", "")
        out["step_errors"] = host.problems
    back = "Check steps.dry_print.note before acting on put_back. " if (dry or {}).get("put_back") else ""
    if host.halted is not None and host.stopped is None:
        modal = host.modal
        if host.rate_refused:
            rest = "Then print again. Cubase refused left_over.refused_file for its sample rate, and left_over.track_id is an empty track."
        elif host.new_track:
            rest = ("The print is on its track. Only the rest of the source mute is missing." if host.event
                    else "Then import left_over.file onto left_over.track_id with audio_import.")
        else:
            rest = "Then import left_over.file with audio_import, without track." if host.wav else "Then print again."
        out.update(status="incomplete", busy=True, reason="modal_dialog_open" if modal else "user_activity", stopped_by=host.halted,
                   **({"dialogs": host.dialogs} if modal else {}),
                   next=("Leave the dialog to the user and wait. " if modal else "Wait for the user. ") + back + rest)
        out["error"] = "The print stopped before its end. " + host.halted
    elif host.export_refusal is not None and host.touched:
        out["error"] = ("The export was refused. Nothing was imported. " if not host.new_track else "The export at the next sample rate was refused. ") + (
            "" if not dry else "The channel is not all back: see steps.dry_print.put_back. " if back else
            "The channel was changed for the print and is back, but the fader stays where something else moved it. " if host.moved else
            "The channel was changed for the print and is back as it was. ")
        out["error"] += "Reason: " + host.problems[-1]["error"]
    elif back and host.stopped is None and out.get("status") == "applied":
        # The print is where it was asked for, the user's channel is not: a batch must not edit or save on top of that.
        out.update(status="incomplete", error="The print is on its track, but the channel is not all back as it was.",
                   next="Read steps.dry_print.note and compare current settings first. Do not print again.")
    if host.stopped is not None:
        stop = dict(host.stopped)
        if host.running is not None:
            from .cooperation import current
            run, job = host.running, host.running["job_id"]
            if (turn := current()) is not None:         # as cooperation.finish for mixdown_start: a batch sends no edit into the render
                turn.pending_export = job
                if turn.unknown and turn.unknown_request == str(job):       # its late start has a name now that can be polled
                    turn.unknown, turn.unknown_request = False, None
                if "export_pending" not in turn.pause_prints:
                    turn.pause_prints.append("export_pending")
            out.update({k: run[k] for k in ("observation", "observation_args", "poll_error", "dialogs", "reason", "busy") if run.get(k) is not None},
                       status="running", terminal=False, job_id=job, possible_file=run.get("target_path"),
                       do_not_replay=True, automatic_retry_allowed=False, collaboration={"pause": True, "reasons": ["export_pending"]},
                       error="Export pending. Nothing was imported and the source was not muted.",
                       next=f"Observe job {job} with audio_export_render(action='mixdown_poll', job_id={job}). "
                            "A poll never edits the project. After this job ends, compare the channel before restoring any control. "
                            "Only use finish_with after a completed export of the matching file in this project.",
                       finish_with={"tool":"audio_import", "args":{"source_path":run["target_path"], "position":host.start,
                                    "copy_to_project_audio":True, **({"track":host.new_track} if host.new_track else {})}},
                       source_mute_requested=host.ask["mute_source"])
            if host.new_track:
                out["left_over"] = {"track_id": host.new_track, "note": "Made by this call, still empty. The print goes onto it."}
            if isinstance(out.get("render"), dict):
                out["render"]["status"] = "running"
            if warnings:
                out["warning"] = " ".join(warnings)
            return
        step, error = stop.pop("step"), stop.pop("error")
        out.update(stop, status="incomplete", outcome="unknown", result_unknown=True, do_not_replay=True, automatic_retry_allowed=False,
                   retryable=False, unknown_step=step,
                   error=f"The result of {step} is unknown ({error}). It may have taken effect. Nothing more was sent. "
                         + _LOOK.get(step, "Read project_history and project_overview first.") + " Do not print again before that.")
        if host.modal:
            out.update(busy=True, reason="modal_dialog_open", dialogs=host.dialogs, next="Leave the dialog to the user and wait. "
                       "Then read project_history and project_overview. " + back.replace("Then send", "Send"))
        if step == "export" and stop.get("host_exited"):
            out.update(reason="host_exited", error=error,
                       next="Inspect any existing WAV separately. Do not repeat this export.")
        elif step == "export" and host.export_open and stop.get("job_id") is not None:
            out["next"] = (f"Cubase may still be rendering: poll audio_export_render(action='mixdown_poll', job_id={stop['job_id']}) until terminal, "
                           "or read action='mixdown_status' with observation_args. " + back).rstrip()
    if out["status"] == "incomplete" and not (host.event and host.stopped is None and host.halted is None and back):
        left = {k: v for k, v in (("track_id", host.new_track), ("refused_file" if host.rate_refused else "file", host.wav)) if v}
        if left:
            out["left_over"] = {**left, "note": "Made by this call. Not checked again."}
            if host.wav and host.event is None and not host.event_id and host.stopped is None and not host.rate_refused:
                out["left_over"]["finish_with"] = {"tool": "audio_import", "args": {
                    "source_path": host.wav, "position": host.start, "copy_to_project_audio": True, **({"track": host.new_track} if host.new_track else {})}}
                out["left_over"]["note"] += " finish_with puts the file on " + ("that track" if host.new_track else "a new track") + " once the cause is gone."
        if any("no longer active" in x["error"] for x in host.problems):
            out["next"] = f"This print belongs to project {source.project_id}. Make it active with project_switch. " + back + "Go on with left_over."
    else:
        hidden = out.get("source_muted") == "channel" and host.mute_changed
        out["undo_covers"] = ("The project's Undo holds the new track with its audio event" + (" and the muted notes" if host.muted else "")
                              + ", as one step or several: see undo_steps and project_history. The WAV stays on disk."
                              + (" The channel mute is not in it: send unmute." if hidden else "")
                              + (" Nor are the control moves of the dry print." if host.ever or host.fader_from is not None else ""))
        if hidden:
            out["unmute"] = {"tool": "mixer_edit", "args": {"edits": [{"channel": source.channel["id"], "mute": False}]}}
    more = [f for f in dict.fromkeys(host.files) if f != host.wav]
    if more:
        out["other_files"] = {"files": more, "note": "Written for a sample rate the project did not take. Not used."}
    if warnings:
        out["warning"] = " ".join(warnings)


def print_track(studio, source, *, start=None, end=None, start_seconds=None, length_seconds=None, sample_rate=None,
                bit_depth="24", render_type=None, mute_source_events=True, file_stem=None, channel=None, track=None,
                checkpoint=None, directory=None, **_):
    if start_seconds is not None:
        start = f"{start_seconds}s"
    replaced = None
    if length_seconds is not None and source.start_seconds is not None:
        end, length_seconds, replaced = f"{source.start_seconds + length_seconds}s", None, end
    kind = render_type or "dry"
    if kind == "dry":
        from ..adapters import export_ops
        for job, pending in list(export_ops.PENDING_EXPORTS.items()):
            if pending.project_id == source.project_id and export_ops._observe(pending).get("busy") is True:
                if source.created:
                    _drop(source.created)
                raise BridgeError(f"Nothing was written: export {job} is still running, and a dry print would change the channel it may be rendering. "
                                  f"Poll audio_export_render(action='mixdown_poll', job_id={job}) until terminal, then print.", outcome="not_submitted")
    host = _Print16(studio, source, kind)
    host._explicit_export_rate456 = sample_rate is not None
    host.ask = dict(sample_rate=48000 if sample_rate is None else sample_rate,
                    bit_depth=bit_depth or "24", mute_source=mute_source_events, render_type=kind)
    out = _run_print(studio, host, start, end, checkpoint)
    if isinstance(out.get("sample_rate"), dict):
        out["sample_rate"]["requested"] = sample_rate
        if sample_rate is None:
            out["sample_rate"].pop("why", None)
        elif out.get("exported_file") and (out.get("steps") or {}).get("rate_trials"):
            # An import can use a converted copy. Keep the exported file's
            # independently reported format distinct from the new event.
            last = out["steps"]["rate_trials"][-1]
            if last.get("converted_from") == out["exported_file"] and last.get("exported_rate"):
                out["sample_rate"]["exported_hz"] = last["exported_rate"]
                out["sample_rate"]["why"] = "The exported WAV is kept. The imported copy uses the project rate."
    if unused := _not_used(file_stem=file_stem, length_seconds=length_seconds, end=replaced):
        out["not_used"] = {**unused, "why": "The file is named after the track and range. length_seconds needs a start and goes before end."}
    if track is None and channel is not None:
        out["track_from_channel"] = channel
    if directory is None:
        out["defaults_used"] = {"directory": source.directory}
    return out


def _run_print(studio, host, start, end, checkpoint):
    from .cooperation import current
    source, ask = host._source, host.ask
    host.until = time.monotonic() + (WAIT_SECONDS_BATCH if current() is not None else WAIT_SECONDS)
    try:
        out = type(studio)._print_instrument_track(
            host, source.name, directory=source.directory, start=start, end=end, checkpoint=checkpoint, **ask,
            channel=source.channel.get("name") or source.channel["id"], family=source.family)
    except Exception as exc:
        if not host.touched:
            raise
        # Something was written: the reply names it. An exception alone would lose the way back.
        host.problems.append({"step": "print", "error": str(exc)})
        if isinstance(exc, ModalDialogUp):
            host._dialog(exc)
        out = {"action": "render_in_place", "status": "incomplete", "error": "The print did not complete.", "source_track": source.name,
               "steps": {"dry_print": host.dry_report} if host.dry_report else {},
               **({"rendered_event_id": host.event} if isinstance(host.event, str) else {})}
    finally:
        # Cubase may still write into the folder while the export runs or its result is unknown.
        if source.created and not host.export_open:
            _drop(source.created)
    out.update(source.notes, project_id=source.project_id, source_track_id=source.track_id, exported_channel_id=source.channel["id"])
    if host.new_track:
        out["rendered_track_id"] = host.new_track
    if host.event_id and not out.get("rendered_event_id"):
        out["rendered_event_id"] = host.event_id
    if source.stack is not None:
        out["stack_track_id"] = source.stack["track_id"]
    _finish_print(host, out)
    if host.export_refusal is not None and host.stopped is None and not host.touched:
        raise host.export_refusal       # nothing was written: the plain refusal says all
    return out


def _musical_render455(s, tree, node, ref, unused):
    # This native operation renders every Part separately. Do not replace a
    # request for a window in time, a channel print, or the sound of a Stack.
    if node.get("native_class_family") not in ("native_instrument_track_event", "native_midi_track_event"):
        return False
    flags = (s.only.status.get("read_chain") or {}).get("project_features") or {}
    if flags.get("native_render_music_v1") is not True:
        return False
    if any(unused.get(k) is not None for k in ("start", "end", "start_seconds", "length_seconds", "file_stem")):
        return False
    from .host16_features import stack_roles
    roles, incomplete = stack_roles(tree)
    if ref in roles:
        return False
    if incomplete or "instrument_stacks" not in tree:
        # An unrelated unknown folder cannot contain a top-level source.
        return len(node.get("event_path") or ()) == 1
    return True


def _render_in_place(v, *, track, channel, directory, render_type, mute_source_events, auto_retain, sample_rate,
                     project_id, checkpoint, **unused):
    from . import host16_reads as R
    from .. import facade16 as F16
    from ..adapters.export_ops import run_render_in_place
    asked = track or channel
    if not asked:
        raise ValueError("action='render_in_place' requires a source track ID or name.")
    with v.mailbox.session() as s:
        if project_id is not None and s.project.id != project_id:
            raise ValueError(f"Nothing was written: project_id {project_id!r} is not the active project ({s.project.id!r}).")
        tree = s.tree()
        ref = F16._track_refs(s, [asked], tree=tree)[0]
        node = R._tracks(tree)[ref]
        music = (track is not None and channel is None and sample_rate is None
                 and unused.get("bit_depth") in (None, "32f")
                 and _musical_render455(s, tree, node, ref, unused))
        if not music and "audio" not in str(node.get("native_class_family")):
            if render_type is not None and render_type not in SIGNAL:
                raise ValueError("Choose a render_type from " + ", ".join(SIGNAL))
            source = PrintSource(v, s, tree, ref, node, asked)
            first = unused.get("start_seconds")
            if first is None and unused.get("length_seconds") is not None and unused.get("start") is not None:
                first = next(iter(v._positions_seconds(s, s.project, [unused["start"]], None)))
            source.start_seconds = first
            if mute_source_events:
                source.range_in_ticks(v, s, *(unused.get(k) for k in ("start", "end", "start_seconds", "length_seconds")))
            source.directory, source.created = _folder(s, directory, "Rendered")
            return source           # facade16 runs the sequence outside this session: every step is a tool call of its own
        folder, created = _folder(s, directory, "Rendered")
        s.timeout = max(float(getattr(s, "timeout", 0) or 0), 120.0)
        out = None
        try:
            out = run_render_in_place(s, s.project, ref, folder, render_type=render_type or "dry",
                                      mute_source_events=mute_source_events, auto_retain=auto_retain,
                                      checkpoint=checkpoint)
        finally:
            # Dropped only when the render certainly did not run, or ended with a result and no file.
            ran = s.turn.mutated and (out is None or out.get("status") == "incomplete")
            if (created and not (ran or _unsettled(s, out)) and
                    (out is None or (out.get("status") != "completed" and not any(Path(folder).iterdir())))):
                _drop(created)
        out["sample_rate"] = {"requested": sample_rate, "actual": "project rate"}
        out["range"] = "full_source"
        if music:
            out.update(render_path="native_musical_parts", source_kind=node["native_class_family"])
        products = out.get("product_files")
        if isinstance(products, list) and products:
            rates = [item["wav"].get("sample_rate") for item in products
                     if isinstance(item, dict) and isinstance(item.get("wav"), dict)]
            if len(rates) == len(products) and all(type(r) is int and r > 0 and r == rates[0] for r in rates):
                out["sample_rate"]["observed_hz"] = rates[0]
        if unused.get("bit_depth") == "32f":
            unused.pop("bit_depth")
        ignored = {k: x for k, x in unused.items() if x is not None}
        if sample_rate is not None and sample_rate != out["sample_rate"].get("observed_hz"):
            ignored["sample_rate"] = sample_rate
        if ignored:
            out["not_used"] = {**ignored, "why": _WHOLE}
        if directory is None:
            out["defaults_used"] = {"directory": folder}
        return out


def run(v, action, *, directory=None, file_stem=None, sample_rate=None, bit_depth=None, channel=None, channels=None,
        start=None, end=None, start_seconds=None, length_seconds=None, auto_verify=True, job_id=None, status_token=None,
        project_id=None, expect_sound=None, track=None, render_type=None, mute_source_events=True, auto_retain=True,
        receipt=None, checkpoint=None, _signal_path=None, channel_limit=None, stop_after_request_id=None):
    if channel_limit is not None and (channels is None or type(channel_limit) is not int or channel_limit < 1):
        raise ValueError("Use a positive channel_limit with channels for separate WAVs.")
    if channels is not None and action != "mixdown_start":
        raise ValueError("Use channels with action='mixdown_start'.")
    from ..adapters.mixdown_status import studio_observation, validate_token
    if stop_after_request_id is not None:
        if action != "mixdown_cancel":
            raise ValueError("Use stop_after_request_id with mixdown_cancel and the observed job_id.")
        return studio_observation(v.studio, project_id, status_token, job_id=job_id,
                                  stop_after_request_id=stop_after_request_id)
    if action == "mixdown_start":
        if status_token is not None:
            validate_token(status_token)
        return _mixdown(v, status_token=status_token, directory=directory or None, file_stem=file_stem,
                        sample_rate=48000 if sample_rate is None else sample_rate, bit_depth="24" if bit_depth is None else bit_depth,
                        channel=channel, channels=channels, channel_limit=channel_limit, start=start, end=end, start_seconds=start_seconds,
                        length_seconds=length_seconds, auto_verify=auto_verify, project_id=project_id,
                        expect_sound=expect_sound, track=track, render_type=render_type, checkpoint=checkpoint)
    if action == "render_in_place":
        return _render_in_place(v, track=track, channel=channel, directory=directory or None, render_type=render_type,
                                mute_source_events=mute_source_events, auto_retain=auto_retain, sample_rate=sample_rate,
                                project_id=project_id, checkpoint=checkpoint, start=start, end=end, start_seconds=start_seconds,
                                length_seconds=length_seconds, bit_depth=bit_depth, file_stem=file_stem)
    if action == "mixdown_status":
        return studio_observation(v.studio, project_id, status_token, job_id=job_id)
    # poll, cancel and the render's undo are the 15 bodies
    return v.audio_export_render(action, job_id=job_id, status_token=status_token, project_id=project_id,
                                 expect_sound=expect_sound, receipt=receipt, checkpoint=checkpoint)
