"""The plug-in's own preset browser on Cubase 16 (lane ui; inventory rows 243 and 246). The steps, the waiting, the checks and the answer
are 15's (adapters/plugin_browser.load_by_browser). Only the addressing differs: the 16 bridge names an instrument by its mixer channel."""
from __future__ import annotations

import os
import re
from pathlib import Path

from .mailbox import BridgeError

FLAG = "plugin_editor_v1"
OWNER = "plugin_editor_owner_v1"
_REF = "1"                              # what 15's adapter carries as the track; never sent
_STILL_OPEN = "close_the_open_bridge_editor_receipt_first"
_ALREADY_OPEN = "editor_already_open_not_opened_by_bridge"


def served(only) -> bool:
    flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features")
    return isinstance(flags, dict) and flags.get("plugin_editor_open_v1", flags.get(FLAG)) is True


def input_served(only, method="message") -> bool:
    flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features")
    if not served(only):
        return False
    full = flags.get("plugin_editor_input_v1", flags.get(FLAG))
    if method == "message":
        return flags.get("plugin_editor_message_v1", full) is True
    return method in ("input", "virtual") and full is True


class _OwnerChanged(BridgeError):
    """A local identity mismatch. It must stop the outer load, including its ordinary recovery path."""


def changed_target(command, detail):
    op = command.partition(":")[0]
    code = {"open_plugin_editor": "editor_owner_changed_before_open",
            "drop_file_on_plugin_editor": "editor_owner_changed_before_drop"}.get(op)
    if command.startswith("instrument_preset_state:action=capture:"):
        code = "instrument_owner_changed_before_capture"
    return dict(ok=False, submitted=False, mutation_submitted=False, queued=False, read_only=True,
                error=code or "editor_channel_changed", detail=detail, client_refusal=True)


class Wire:
    """The session as 15's browser adapter uses it, for one instrument channel. A refusal comes back as a reply, as on 15: the adapter
    reads it, and an editor that was opened must stay closable whatever the state calls say."""

    def __init__(self, s, native, expected=None):
        self._s, self._native, self._expected = s, native, expected
        self._receipt = None
        features = ((getattr(getattr(s, "only", None), "status", None) or {}).get("read_chain") or {}).get("plugin_features")
        self._features = features if isinstance(features, dict) else {}

    def _pinned(self, command):
        """No extra slot reads. Use the actual slot (or the verified editor open) only, never just the class."""
        op = command.partition(":")[0]
        capture = command.startswith("instrument_preset_state:action=capture:")
        editor = op in ("open_plugin_editor", "drop_file_on_plugin_editor")
        if not self._expected or not (capture or editor):
            return command
        if self._features.get("instrument_preset_owner_v1" if capture else OWNER) is not True:
            return command
        channel = f"{self._s.project.id}.{self._native}"
        where = f":track_id={self._native}:"
        if where not in command:
            raise _OwnerChanged("The editor channel changed. No command was sent.", outcome="not_submitted")
        expected = self._expected
        prefix = channel + ".instrument.0."
        pair = expected[len(prefix):] if isinstance(expected, str) and expected.startswith(prefix) else ""
        if not re.fullmatch(r"[0-9a-fA-F]{1,16}\.[0-9a-fA-F]{1,16}", pair) or not all(int(i, 16) for i in pair.split(".")):
            raise _OwnerChanged("The editor target changed. No command was sent.", outcome="not_submitted")
        # scopedAddress uses the canonical lowercase hex tokens emitted by the slot inventory.
        node, controller = [format(int(i, 16), "x") for i in pair.split(".")]
        if self._features.get("instrument_preset_owner_v1") is True:
            from .host16_instrument_state import owner_for
            owner, mismatch = owner_for(self._s, channel, self._native, prefix + node + "." + controller)
            if mismatch or not owner:
                raise _OwnerChanged((mismatch or {}).get("error") or "Unconfirmed editor owner.", outcome="not_submitted")
        else:
            # Independent grammar features. An editor-only bridge need not support state capture.
            owner = f"owner_node={node}:owner_controller={controller}:"
        if op == "open_plugin_editor":
            return command.replace(":cid=", ":" + owner.replace("owner_", "") + "cid=", 1)
        if op == "drop_file_on_plugin_editor" and self._receipt:
            owner += f"owner_editor={self._receipt}:"
        return command.replace(where, where + owner, 1)

    def _learn_open(self, reply):
        receipt = reply.get("editor_receipt")
        if (self._features.get(OWNER) is not True or type(receipt) is not int or receipt <= 0
                or reply.get("result_unknown") or not (reply.get("ok") is True or reply.get("submitted") is True)):
            return
        self._receipt = receipt
        if self._expected:
            return
        after = reply.get("after") or {}
        node, ctrl = after.get("node_identity_token"), after.get("controller_identity_token")
        if (after.get("editor_open") is True and all(isinstance(x, str) and re.fullmatch("[0-9a-fA-F]{1,16}", x)
                                                     and int(x, 16) for x in (node, ctrl))):
            self._expected = f"{self._s.project.id}.{self._native}.instrument.0.{node}.{ctrl}"

    def __getattr__(self, name):
        return getattr(self._s, name)

    def _send(self, command, writes, checkpoint):
        from .host16_contract import executed
        from .host16_ladder import busy
        try:
            command = self._pinned(command)
        except _OwnerChanged as exc:
            return changed_target(command, str(exc))
        try:
            reply = self._s.ladder.run(command, writes=writes, checkpoint=checkpoint)
        except ValueError as exc:       # the mailbox words a refused first write itself (Session16.native)
            reply = getattr(exc, "reply", None)
            if not isinstance(reply, dict):
                raise
        if command.startswith("open_plugin_editor:") and reply.get("error") in (
                "plugin_target_instance_changed", "plugin_target_project_changed", "plugin_target_channel_changed"):
            # select::open may reject the instance before the editor-specific guard. Preserve the
            # original code and request id. The editor was not acquired; no recovery gesture is ours.
            known = (reply.get("ok") is False and reply.get("mutation_submitted") is False
                     and not executed(reply) and not reply.get("editor_receipt") and not reply.get("result_unknown"))
            return {**reply, "owner_changed_before_open": True, "submitted": False if known else reply.get("submitted"),
                    "do_not_replay": True, "automatic_retry_allowed": False}
        if reply.get("error") == "host_busy" and not executed(reply):
            raise busy(reply, self._s.only)
        if (command.partition(":")[0] == "open_plugin_editor"
                and reply.get("error") in (_STILL_OPEN, _ALREADY_OPEN)):
            # Neither a previous bridge receipt nor an already-open slot belongs to this open.
            # Keep the diagnostic but never make an echoed id available as a cleanup capability.
            refusal = reply.get("submitted") is False and reply.get("ok") is not True and not executed(reply)
            return {**reply, "ok": False, "busy": True, "editor_receipt": 0, "editor_busy": refusal,
                    "result_unknown": not refusal, "outcome": "not_submitted" if refusal else "unknown",
                    "automatic_retry_allowed": False, "do_not_replay": True}
        if command.startswith("open_plugin_editor:"):
            self._learn_open(reply)
        return reply

    def call(self, command, *, writes=False, checkpoint=None):
        op = command.partition(":")[0]
        if op == "instrument_preset_state":      # lane presets serves it, with the channel in place of the track
            head, mark, tail = command.partition(f":track_ref={_REF}:")
            if not mark:
                raise ValueError("Only requests about this instrument can be sent here.")
            translated = f"{head}:track_id={self._native}:{tail}"
            try:
                # Preserve Session16's turn and receipt accounting for the browser's state path.
                return self._s.native(self._pinned(translated), writes=writes, checkpoint=checkpoint)
            except _OwnerChanged as exc:
                return changed_target(command, str(exc))
            except ValueError as exc:
                # The mailbox can raise a named pre-write refusal instead of returning it.
                reply = getattr(exc, "reply", None)
                if not isinstance(reply, dict) or reply.get("error") != "instrument_owner_changed_before_capture":
                    raise
                return reply
        command = command.replace(f":track_ref={_REF}:", ":", 1)
        return self._send(command, writes, checkpoint)


def load_by_browser(studio, only, track, name, *, foreground="auto", checkpoint=None, profile=None, keep_browser_open=False, slot=None, expected_plugin_id=None) -> dict:
    """15: facade.CubaseStudio._load_by_browser (baseline-D156/client/cubase_mcp/facade.py), same arguments after `only`, same answer."""
    from .. import facade as F, facade16 as F16
    from ..adapters.plugin_browser import load_by_browser as run, profile_for, why_not_profiled
    from .host16_mixer import Mixer
    if slot is None:
        from .host16_instrument_state import preset_slots
        slot = ((preset_slots(studio, only, channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
    from .sound_outcome import browser_target, instance
    if mismatch := browser_target(slot, expected_plugin_id):
        return {**mismatch, "route": "plugin_browser", "track": track}
    none = {"status": "not_loadable", "written": False, "route": "plugin_browser", "track": track}
    if slot.get("state") != "loaded":
        return {**none, "why_not": "The track has no instrument loaded; load one with plugin_load first."}
    cid = str(slot.get("class_id") or "").upper()
    cid = cid if cid.strip("0") else ""              # an older bridge does not read the class
    profile = profile or profile_for(cid, slot.get("name"))
    if profile is None:
        return {**none, "plugin": slot.get("name"), "why_not": why_not_profiled(slot.get("name"))}
    expected = {str(v).upper() for v in profile.get("class_ids") or []}
    if cid and expected and cid not in expected:
        return {**none, "plugin": slot.get("name"), "why_not": "The instrument changed before browser input."}
    cid = cid or str(next(iter(profile.get("class_ids") or []), "")).upper()      # the bridge compares it with the class in the slot
    if not cid:
        return {**none, "plugin": slot.get("name"), "why_not": "The class of the loaded instrument could not be read."}
    method = str(profile.get("method") or "message")
    if not input_served(only, method):
        refusal = {"input": "plugin_editor_physical_input_not_observed_on_16",
                   "virtual": "plugin_editor_virtual_input_not_observed_on_16"}.get(method, "plugin_editor_input_not_observed_on_16")
        return {**none, "plugin": slot.get("name"), "submitted": False,
                "reason": refusal,
                "why_not": f"This bridge can open and close the instrument editor but cannot drive its browser with {method} (U16). "
                           "Use a .vstpreset for this instrument when available."}
    cache = studio.__dict__.setdefault("_browser_contexts", {})
    pid = str(instance(slot) or "")

    def go(s):
        mixer = Mixer(s)
        channel = mixer.resolve(slot.get("channel_id") or track)
        native = mixer.native(channel)
        key = (s.project.id, native, cid, pid)
        _close(s, cache, key)
        out = run(Wire(s, native, pid or None), s.project, native_track=native, track_ref=_REF, cid=cid, query=name, profile=profile,
                  archive_root=Path(os.environ.get("LOCALAPPDATA") or Path.home()) / "Cubase MCP" / "preset-archives", foreground=foreground,
                  cubase_pid=s.project.pid, checkpoint=checkpoint, capture_window=lambda handle: studio.window_capture(window=handle, max_side=1200)[1],
                  reuse_context=cache.pop(key, None), keep_open=keep_browser_open, plugin_id=pid or None)
        kept = out.pop("_browser_context", None)
        if kept is not None:
            cache[key] = kept
        if out.get("status") in ("loaded", "loaded_other") or out.get("result_unknown") is True:
            F._forget_slot_parameter_caches(channel, "instrument", 0)
        return {**out, "track": track}
    return F16._with_session(studio, only, "instrument_preset_load", go)


def retire_for_state313(studio):
    """Detach the search context, retaining its exact editor receipt for cleanup."""
    cache = getattr(studio, "_browser_contexts", None)
    if not cache:
        return
    from dataclasses import replace
    for key, ctx in list(cache.items()):
        if not ctx.close_only:
            cache[key] = replace(ctx, close_only=True)


def prepare_file313(studio):
    """Do not close a parked editor during user input. This is not an editor load."""
    if not getattr(studio, "_browser_contexts", None):
        return
    from .cooperation import current
    turn = current()
    if turn is not None and turn.browser_busy312():
        retire_for_state313(studio)
    else:
        studio._close_cached_browsers()


def _close(s, cache, keep=None) -> int:
    from ..adapters.plugin_browser import close_browser_context
    closed = 0
    for key in [k for k, ctx in cache.items() if k != keep or getattr(ctx, "close_only", False)]:
        ctx = cache.pop(key)
        if ctx.project_id == s.project.id and close_browser_context(Wire(s, ctx.native_track), s.project, ctx):
            closed += 1
    return closed


def close_cached(studio, keep_key=None) -> int | None:
    """Close the parked editors kept for the next preset. None: this is not a bridge with the 16 editor operations, 15's own way applies."""
    from .. import facade16 as F16
    from .host16_project import expected_16
    if not expected_16(studio):
        return None
    cache = getattr(studio, "_browser_contexts", None) or {}
    if not any(k != keep_key or getattr(ctx, "close_only", False) for k, ctx in cache.items()):
        return 0
    only = F16._census16(studio)
    if only is None or not served(only):
        cache.clear()
        return 0
    try:
        return F16._with_session(studio, only, "instrument_preset_load", lambda s: _close(s, cache, keep_key))
    except (BridgeError, OSError, ValueError):       # best effort, as 15; the bridge names a receipt that is still open
        cache.clear()
        return 0


def available(only, name, args, kwargs) -> bool:
    if name != "instrument_preset_load" or not served(only):
        return False
    if kwargs.get("action", "load") == "close_browser":
        return True
    track, path = (args[0] if args else kwargs.get("track")), (args[1] if len(args) > 1 else kwargs.get("preset_path"))
    return kwargs.get("action", "load") == "load" and kwargs.get("sound_id") is None and not path and bool(track and kwargs.get("name"))


def _window_gone(wire, receipt, reply, info):
    """Only a pending native close needs a look at the same receipt. Never send input."""
    import time
    state = info["window_close"] = reply.get("window_close")
    if state == "gone_at_reply":
        info["window_gone_now"] = True
        return True
    if state not in ("pending_host_destroys_it_after_this_reply_timer_checks_up_to_1000ms", "unverified_timer_unavailable"):
        return False
    end = time.monotonic() + 1.0
    while True:
        seen = wire.call(f"inspect_plugin_editor:closed_receipt={receipt}")
        if not isinstance(seen, dict):
            return False
        if seen.get("id") is not None:
            info["inspect_request_id"] = str(seen["id"])
        if (seen.get("ok") is not True or seen.get("error") or seen.get("result_unknown")
                or seen.get("submitted") or seen.get("mutation_submitted")
                or seen.get("read_only") is not True or seen.get("closed_editor_receipt") != receipt):
            info["inspect_error"] = seen.get("error") or "close_observation_unconfirmed"
            return False
        state = info["window_close"] = seen.get("window_close")
        gone = info["window_gone_now"] = seen.get("window_gone_now")
        # The timer can lag behind this independent visibility read, or never start.
        if gone is True and state in ("gone", "pending", "still_visible_after_1000ms", "unknown"):
            if state == "gone":
                info["gone_after_ms"] = seen.get("gone_after_ms")
            return True
        if state != "pending" or gone is not False or time.monotonic() >= end:
            return False
        time.sleep(0.05)


def _close_one(s, p, key, ctx, checkpoint):
    from ..adapters.plugin_file_drop import _close_wire, editor_released
    from .host16_contract import executed
    from .mailbox import ModalDialogUp
    native, receipt = getattr(ctx, "native_track", None), getattr(ctx, "editor_receipt", None)
    info = {"submitted": False, "plugin_id": getattr(ctx, "plugin_id", None)}
    def failed(reason, unknown=False):
        if unknown and info["submitted"] is not True:
            info["submitted"] = None
        return dict(info, status="incomplete", reason=reason, outcome="unknown" if unknown else "not_submitted")
    if getattr(ctx, "project_id", None) != p.id:
        return failed("cached_editor_project_changed")
    prefix = f"{p.id}.{native}.instrument.0."
    if (not native or not isinstance(info["plugin_id"], str) or not ctx.plugin_id.startswith(prefix)
            or type(receipt) is not int or receipt <= 0 or getattr(ctx, "track_ref", None) != _REF
            or key != (p.id, native, getattr(ctx, "cid", None), ctx.plugin_id) or not getattr(ctx, "cid", None)):
        return failed("unowned_browser_context")
    info["editor_receipt"] = str(receipt)
    wire = Wire(s, native)
    cmd = _close_wire(p, native, ctx.track_ref, ctx.cid, receipt)
    try:
        reply = wire.call(cmd, writes=True, checkpoint=checkpoint)
    except (BridgeError, OSError, ValueError, AttributeError) as exc:
        if getattr(exc, "request_id", None):
            info["close_request_id"] = str(exc.request_id)
        unknown = getattr(exc, "outcome", None) != "not_submitted"
        info.update(submitted=None if unknown else False, detail=str(exc))
        return failed("browser_close_unconfirmed" if unknown else "browser_close_refused", unknown)
    if not isinstance(reply, dict):
        info["submitted"] = None
        return failed("browser_close_unconfirmed", True)
    if reply.get("id") is not None:
        info["close_request_id"] = str(reply["id"])
    reported = reply.get("submitted", reply.get("mutation_submitted"))
    info["submitted"] = reported if type(reported) is bool else None
    if reply.get("error"):
        info["native_error"] = reply["error"]
    before, after = reply.get("before") or {}, reply.get("after") or {}
    if (reply.get("operation", "close_plugin_editor") != "close_plugin_editor"
            or reply.get("section", "Synth") != "Synth" or reply.get("receipt_pending")
            or not isinstance(before, dict) or not isinstance(after, dict)):
        return failed("browser_close_unconfirmed", True)
    for slot in (before, after):
        node, ctrl = slot.get("node_identity_token"), slot.get("controller_identity_token")
        if ((slot.get("class_id") and slot["class_id"] != ctx.cid)
                or (node and ctrl and prefix + f"{node}.{ctrl}" != ctx.plugin_id)):
            return failed("browser_instance_changed", executed(reply))
    if reported is False and not executed(reply):
        released = editor_released(reply, receipt)
        if released:
            info.update(released)
            info["released_editor_receipt"] = str(receipt)
            if released.get("status") == "incomplete":
                return failed(released["reason"])
            return dict(info, status="no_change", reason=reply["window_close"])
        if reply.get("ok") is False:
            return failed(reply.get("error") or "browser_close_refused")
        if (reply.get("ok") is True and not reply.get("error") and not reply.get("editor_receipt")
                and not reply.get("open_editor") and not reply.get("closed_editor_receipt")
                and not reply.get("released_editor_receipt")
                and before.get("editor_open") is False and after.get("editor_open") is False):
            return dict(info, status="no_change", reason="editor_already_closed", editor_closed=True)
        return failed("browser_close_refused")
    if (reply.get("ok") is not True or reply.get("error") or reply.get("result_unknown") is not False
            or reported is not True or reply.get("mutation_submitted") is False
            or reply.get("closed_editor_receipt") != receipt or reply.get("editor_receipt")
            or reply.get("open_editor") or reply.get("released_editor_receipt")
            or after.get("editor_open") is not False):
        return failed("browser_close_unconfirmed", True)
    info["editor_closed"] = True
    try:
        if _window_gone(wire, receipt, reply, info):
            return dict(info, status="applied")
    except (BridgeError, ModalDialogUp, OSError, ValueError, AttributeError) as exc:
        info["inspect_error"] = str(exc)
    return failed("browser_window_not_confirmed", True)


def _close_requested(studio, only, checkpoint):
    """Explicit command only. Consume the existing cache once, even when a subsequent read fails."""
    from .. import facade16 as F16
    cache = getattr(studio, "_browser_contexts", None) or {}
    out = {"status": "no_change", "closed_browsers": 0, "submitted": False, "scope": "cached_preset_browsers"}
    if not cache:
        return dict(out, reason="no_cached_browser", note="This client has no parked preset browser. No window was addressed.")
    entries = list(cache.items())
    cache.clear()  # batch cleanup must not replay a failed or unconfirmed close
    rows = out["browsers"] = []
    entered = False
    def go(s):
        nonlocal entered
        project = s.project
        entered = True
        for key, ctx in entries:
            row = _close_one(s, project, key, ctx, checkpoint)
            rows.append(row)
            if row["status"] == "incomplete":
                break
        return out
    if not served(only):
        rows.append(dict(status="incomplete", outcome="not_submitted", reason="editor_close_unavailable", submitted=False))
    else:
        try:
            F16._with_session(studio, only, "instrument_preset_load", go)
        except (BridgeError, OSError, ValueError) as exc:
            if entered:
                raise
            return dict(out, status="incomplete", outcome="not_submitted", reason="browser_context_unavailable",
                        not_attempted=len(entries), automatic_retry_allowed=False, error=str(exc))
    count = out["closed_browsers"] = sum(row["status"] == "applied" for row in rows)
    last = rows[-1]
    out["submitted"] = True if count else last["submitted"]
    if "close_request_id" in last:
        out["request_id"] = last["close_request_id"]
    if last["status"] == "incomplete":
        unknown = last["outcome"] == "unknown"
        return dict(out, status="incomplete", reason=last["reason"], result_unknown=unknown,
                    outcome="unknown" if unknown else "partially_applied" if count else "not_submitted",
                    do_not_replay=True, automatic_retry_allowed=False, not_attempted=len(entries)-len(rows),
                    error="Browser close unconfirmed. Do not repeat the close." if unknown else
                          "The requested browser could not be closed. The current editor was left alone.")
    return dict(out, status="applied") if count else dict(out, reason=last["reason"])


def route(name, studio, only, args, kwargs):
    if kwargs.get("action", "load") == "close_browser":
        return _close_requested(studio, only, kwargs.get("checkpoint"))
    from . import batch_scope
    from ..kontakt_loader import is_kontakt_class, is_kontakt_path
    foreground, wanted = kwargs.get("foreground", "auto"), kwargs["name"]
    if foreground not in ("auto", "allow", "refuse"):
        raise ValueError("foreground must be 'auto', 'allow' or 'refuse'.")
    track, batch = (args[0] if args else kwargs.get("track")), batch_scope.current()
    from .host16_instrument_state import preset_slots
    slot = ((preset_slots(studio, only, channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
    if is_kontakt_path(wanted) or slot.get("state") == "loaded" and is_kontakt_class(slot.get("class_id")):
        from . import host16_kontakt as kontakt        # Kontakt files go through the file drop (row 245, lane presets)
        return kontakt.route(name, studio, only, args, kwargs)
    return load_by_browser(studio, only, track, wanted, foreground=foreground, checkpoint=kwargs.get("checkpoint"), slot=slot,
                           keep_browser_open=bool(kwargs.get("keep_browser_open")) and batch is not None and not batch.per_call)


__all__ = ["FLAG", "available", "close_cached", "load_by_browser", "route", "served"]
