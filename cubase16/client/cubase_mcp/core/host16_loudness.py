"""16's existing Cubase BigMeter. A measured reference is distinct from a verified Main input."""
from __future__ import annotations

from math import isclose, isfinite
import re

from ..adapters.meter_ops import parse_master_loudness
from .host16_p4 import _bad, _checked, _main_range_hint, _main_reference217, _master_audit

H3 = "inspect_master_loudness_h3"
AUDIT = "inspect_master_loudness"
MISSING = ("VU_channel_absent", "big_meter_not_initialized", "big_meter_has_no_effect")
START = "This bridge can only observe an existing meter. No playback, panel or meter setting was changed."
ORIGIN = ("Cubase's existing Loudness Meter. Its selected input is not verified as Main. "
          "Integrated, range, maxima and true peak are meter history, not an interval or current peak.")
# Observed catalog, unit strings, step/flag/unit ids and endpoints on Cubase 16.
FIELDS = {
    1: ("Momentary", "momentary_lufs"), 2: ("ShortTerm", "short_term_lufs"),
    3: ("Integrated", "integrated_lufs"), 8: ("MomentMax", "momentary_max_lufs"),
    9: ("ShortTermMax", "short_term_max_lufs"), 10: ("LoudnessRange", "loudness_range_lu"),
    11: ("TruePeak", "true_peak_dbtp"), 71: ("State", "gate_state"),
    13: ("ActLM", "measurement_enabled"), 104: ("Hold On Stop", "hold_on_stop"),
    74: ("ScaleLU", "scale_display"),
}
LEVELS = tuple(FIELDS[i][1] for i in (1, 2, 3, 8, 9, 10, 11))


def supported(only):
    chain = (getattr(only, "status", None) or {}).get("read_chain") or {}
    return (chain.get("project_features") or {}).get("existing_loudness_observation_v1") is True


def _number(v):
    return type(v) in (int, float) and isfinite(v)


def _one(reply, key, pid):
    rows = reply.get(key)
    if not isinstance(rows, list):
        return {}
    found = [row for row in rows if isinstance(row, dict) and row.get("id") == pid]
    return found[0] if len(found) == 1 and type(found[0]["id"]) is int else {}


def _values(raw):
    """Return controller plain values, never values inferred from the mixer's channel peaks."""
    data = {}
    for key, (title, name) in FIELDS.items():
        info = _one(raw, "catalog", key)
        val = _one(raw, "candidates", key)
        step = int(key in (71, 13, 104, 74))
        flags = 0 if key in (13, 104, 74) else 2
        units = {10: "LU", 11: "dB", 13: "On/Off", 104: "On/Off"}.get(key, "")
        endpoints = (0, 1) if step else (0, 100) if key == 10 else (-80, 48)
        norm, plain = val.get("normalized"), val.get("plain")
        display = val.get("display")
        if (info.get("title") != title or info.get("units") != units or
                any(type(info.get(k)) is not int or info[k] != v for k, v in
                    (("unit_id", int(key == 71)), ("flags", flags), ("steps", step))) or
                type(val.get("catalog_hits")) is not int or val["catalog_hits"] != 1 or
                val.get("issue", True) is not None or not _number(norm) or not 0 <= norm <= 1 or
                not _number(plain) or not all(_number(val.get(k)) and val[k] == v for k, v in
                                              zip(("plain_at_zero", "plain_at_one"), endpoints)) or
                not isclose(plain, endpoints[0] + norm * (endpoints[1] - endpoints[0]), abs_tol=1e-5) or
                step and plain not in (0, 1)):
            return None, "meter_parameter_unverified_" + title
        if key == 74:
            if plain != 0 or display != "LUFS":
                return None, "meter_scale_not_confirmed_as_LUFS"
            data[name] = display
        elif key in (13, 104):
            data[name] = bool(plain)
        elif not step and key != 10 and (norm == 0 or display == "--"):
            if norm != 0 or plain != -80 or display != "--":
                return None, "meter_floor_unverified_" + title
            data[name] = None
        else:
            data[name] = plain
    return data, None


def _frame(s, raw):
    p = s.project
    r = _checked(s, raw, H3)
    ref = r.get("main_output_reference") or {}
    optional = r.get("meter_observation")
    start, end = r.get("observation_start_ms"), r.get("observation_end_ms")
    token = r.get("source_token")
    if (r.get("audit_only") is not True or r.get("owner_scope_verified") is not False or
            r.get("same_instance_verified") is not True or r.get("plugin_fault") is not None or
            r.get("id") is None or r.get("availability") != "unavailable" or r.get("loudness") is not None or
            any(r.get(k) is not False for k in ("reset_called", "setter_called", "meter_created")) or
            type(r.get("controller_calls")) is not int or r["controller_calls"] <= 0 or
            r.get("plugin_calls") != r["controller_calls"] or
            not isinstance(r.get("references"), dict) or
            any(r["references"].get(k) is not True for k in ("acquired", "released")) or
            not isinstance(ref, dict) or any(ref.get(k) is not True for k in
                ("meter_chain_stable", "controller_chain_present", "internal_effect_class")) or
            not isinstance(token, str) or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}", token) or
            type(start) is not int or type(end) is not int or not 0 <= start <= end or
            r.get("timestamp_basis") != "monotonic_observation_not_audio_thread"):
        _bad(r, "loudness source, identity, clock or controller changed")
    playing = r.get("transport_playing_after")
    recording = r.get("transport_recording_after")
    out = parse_master_loudness(dict(ok=True, read_only=True, id=r.get("id"),
        transport_playing=playing, sample_timestamp_ms=end, timestamp_basis=r["timestamp_basis"]))
    out.update(project_id=p.id, source="cubase_big_meter", source_token=token, source_note=ORIGIN,
               source_attribution="unresolved", meter_source_verified=False, selected_channel_verified=False,
               audit_only=False, live_lufs_supported=True, big_meter_present=True, effect_present=True,
               vu_present=True, transport_recording=recording, observation_start_ms=start,
               native_diagnostics={k:r[k] for k in ("meter_created", "controller_calls", "owner_scope_verified",
                                                   "audit_only", "availability_reason") if k in r},
               explicit_measurement=_main_range_hint())
    _main_reference217(r, p, out)
    def unavailable(why):
        return dict(out, availability="unavailable", availability_reason=why, measurement_state="unavailable")
    if type(r.get("catalog_unreadable")) is not int or r["catalog_unreadable"] != 0:
        return unavailable("meter_catalog_incomplete")
    if (not isinstance(playing, bool) or not isinstance(recording, bool) or
            r.get("transport_playing_before") is not playing or r.get("transport_recording_before") is not recording):
        return unavailable("transport_changed_during_meter_read")
    values, issue = _values(r)
    if issue:
        return unavailable(issue)
    if optional is not None:
        if (not isinstance(optional, dict) or optional.get("kind") != out["source"] or
                optional.get("scale_display") != values["scale_display"] or
                not isinstance(optional.get("meter_token"), str) or
                not re.fullmatch("[1-9a-f][0-9a-f]{0,15}", optional["meter_token"]) or
                optional.get("source_attribution") not in ("single_output_reference", "unresolved")):
            return unavailable("meter_observation_inconsistent")
        out["meter_token"] = optional["meter_token"]
        if (optional["source_attribution"] == "single_output_reference" and out.get("main_output")
                and ref.get("vu_bus_distinct") is True and ref.get("output_count") == 1):
            out["source_attribution"] = "single_output_reference"
    out.update({k:values[k] for k in ("scale_display", "gate_state", "hold_on_stop", "measurement_enabled")})
    if not values["measurement_enabled"]:
        return unavailable("loudness_measurement_disabled")
    out.update(values)
    present = any(out[k] is not None for k in LEVELS[:2])
    history = any(out[k] is not None for k in LEVELS[2:] if k != "loudness_range_lu")
    out.update(availability="stale", history_present=history, momentary_signal=out["momentary_lufs"] is not None)
    if not present and not history and out.get("loudness_range_lu") == 0:
        out["native_diagnostics"]["unmeasured_range_lu"] = out["loudness_range_lu"]
        out["loudness_range_lu"] = None
    if not present and not history and playing:
        out.update(measurement_state="awaiting_sample", availability_reason="no_valid_current_sample_yet")
    elif not present:
        out.update(measurement_state="no_signal", availability_reason=(
            "no_current_loudness_history_retained" if history else "no_current_loudness"))
    elif not playing:
        out.update(measurement_state="held" if out["hold_on_stop"] else "stopped",
                   availability_reason="transport_stopped_with_native_hold" if out["hold_on_stop"] else "transport_stopped")
    else:
        out.update(measurement_state="snapshot", availability_reason="recent_native_loudness_change_unverified")
    return out


def _missing_meter(raw, p, *, reasons=MISSING):
    """Accept the two native read refusals, never a fault, handoff or ambiguous operation."""
    if not isinstance(raw, dict) or raw.get("ok") is not False or raw.get("error") not in reasons:
        return False
    from .host16_contract import executed
    from .host16_outcomes import uncertain
    # p4m::refusal explicitly negates execution and submission. The zero-call
    # mx::finish branch (resolved by H3 before acquiring a controller) reports
    # latched instead and carries neither field.
    shape = (raw.get("executed") is False and raw.get("mutation_submitted") is False or
             "executed" not in raw and "mutation_submitted" not in raw and raw.get("latched") is False)
    from .host16_ladder import _check_scope
    from .mailbox import BridgeError
    try:
        _check_scope(p, raw, project=True)
    except BridgeError:
        return False  # keep the original native failure
    return (shape and raw.get("read_only") is True and raw.get("project_touched") is False
            and all(raw.get(k, False) is False for k in ("latched", "session_changed", "busy",
                                                        "reset_called", "meter_created"))
            and all(raw.get(k, True) is True for k in ("same_project_verified", "observation_only",
                                                      "active_root_unchanged", "active_project_unchanged"))
            and raw.get("operation", H3) == H3 and raw.get("expected_pid", p.pid) == p.pid
            and raw.get("build_id", p.build_id) == p.build_id
            and all(type(raw.get(k)) is int and raw[k] == 0 for k in ("writes_performed", "host_calls_this_request"))
            and not raw.get("controller_calls") and not raw.get("plugin_calls") and not raw.get("plugin_fault")
            and not executed(raw) and not uncertain(raw))


_NO_CONTROLLER459 = ("big_meter_effect_not_internal", "big_meter_controller_chain_unconfirmed",
                     "big_meter_controller_gate_refused")


def _denied_controller459(raw, project):
    # Only pre-controller resolve217 refusals. An unknown, pending, stale or
    # faulted result must follow the original failure path, including in "both".
    return (_missing_meter(raw, project, reasons=_NO_CONTROLLER459)
            and not any(raw.get(k) for k in ("pending_batch", "receipt_pending", "recovered_from_archive",
                                             "active_project_changed", "host_fault", "faulted", "handed_back")))


PREPARE483 = "prepare_master_loudness"
PREVIOUS_METER = True


def _fresh483(row):
    from .host16_outcomes import uncertain
    return (isinstance(row, dict) and not uncertain(row)
            and not any(row.get(k) for k in (
                "pending_batch", "receipt_pending", "pending_receipt", "recovered_from_archive",
                "active_project_changed", "session_changed", "host_fault", "faulted", "handed_back",
                "busy", "latched", "plugin_fault", "pending"))
            and all(row.get(k, True) is True for k in (
                "active_root_unchanged", "active_project_unchanged", "same_project_verified")))


def _prepare483(s, observed, *, with_channels, check_level):
    """Only after a scoped, fresh cold observation. No re-entry from the post-prepare read."""
    from .mailbox import BridgeError
    from .host16_ladder import _check_scope
    p = s.project
    if check_level:
        # The turn's status may predate another controller read. Ask the existing
        # side ladder for the live level, never lower a newer PP2 to PP1.
        s.ladder.ensure_side("plugin_parameter_level", 1, how="read level 3")
    r = s.native(f"{PREPARE483}:{p.wire}")
    _check_scope(p, r, sent=True, project=True)
    def unknown():
        error = BridgeError("Meter startup was not confirmed. Do not repeat the request.",
                            outcome="unknown", request_id=r.get("id") if isinstance(r, dict) else None)
        error.no_rerun = True
        raise error
    if not _fresh483(r) or r.get("build_id", p.build_id) != p.build_id:
        unknown()
    count = r.get("host_calls_this_request")
    if (type(count) is not int or r.get("project_touched") is not False or
            type(r.get("writes_performed")) is not int or r["writes_performed"] != 0 or
            r.get("reset_called", False) is not False or r.get("setter_called", False) is not False):
        unknown()
    info = {k:r[k] for k in ("meter_created", "meter_present", "controller_matched",
                             "host_calls_this_request", "error") if k in r}
    if r.get("id") is not None:
        info["request_id"] = str(r["id"])
    if r.get("ok") is not True:
        if (r.get("ok") is not False or count or r.get("meter_created")
                or r.get("submitted") or r.get("executed") or r.get("mutation_submitted")):
            unknown()
        if r.get("error") not in ("provider_absent", "meter_provider_not_invoked",
                                   "VU_channel_absent", "previous_meter_prepare_unconfirmed"):
            raise BridgeError(r.get("error") or "The current meter is unavailable.",
                              outcome="not_submitted", request_id=r.get("id"))
        out = observed() if callable(observed) else dict(observed)
        out.pop("hint", None)
        out["availability_reason"] = r["error"]
        out["meter_startup"] = info
        return out
    if (r.get("operation") != PREPARE483 or r.get("expected_pid") != p.pid
            or r.get("active_root") != p.root or r.get("same_project_verified") is not True
            or r.get("runtime_only") is not True or r.get("meter_present") is not True
            or r.get("reset_called") is not False or r.get("setter_called") is not False
            or not ((count == 1 and r.get("meter_created") is True and r.get("controller_matched") is True)
                    or (count == 0 and r.get("meter_created") is False and r.get("controller_matched") is None))):
        unknown()
    # Measurements come from the separate existing-meter path. A missing
    # effect or a late first sample cannot authorize another preparation.
    out = _observe483(s, passive=True, with_channels=with_channels, pp_ready=True)
    out.pop("hint", None)
    out["meter_startup"] = info
    if out.get("availability_reason") in MISSING:
        out["hint"] = "The meter was present at startup. Current measurement data are unavailable."
    return out


def observe(s, *, passive=True, with_channels=False, previous_meter=None):
    """A sample series may initialize at its first observation only."""
    chain = (getattr(getattr(s, "only", None), "status", None) or {}).get("read_chain") or {}
    pp = chain.get("plugin_parameters") or {}
    enabled = (passive and supported(getattr(s, "only", None))
               and (chain.get("project_features") or {}).get("native_meter_start_v1") is True
               and pp.get("compiled") is not False and not pp.get("faulted"))
    pp_ready = (isinstance(previous_meter, dict) and previous_meter.get("source") == "cubase_big_meter"
                and previous_meter.get("project_id") == s.project.id)
    out = _observe483(s, passive=passive, with_channels=with_channels, pp_ready=pp_ready,
                      may_prepare=enabled and previous_meter is None)
    if enabled and "meter_startup" not in out:
        out.pop("hint", None)
    return out


def _observe483(s, *, passive=True, with_channels=False, pp_ready=False, may_prepare=False):
    p = s.project
    def audit():
        nonlocal may_prepare
        r = _checked(s, s.native(f"{AUDIT}:{p.wire}:audit=1"), AUDIT)
        may_prepare = may_prepare and _fresh483(r)
        out = _master_audit(r, p)
        if passive and supported(getattr(s, "only", None)) and r["availability_reason"] in MISSING:
            out["hint"] = START
        return out
    if not passive or not supported(getattr(s, "only", None)):
        return audit()
    pp = (s.only.status["read_chain"].get("plugin_parameters") or {})
    level = pp.get("plugin_parameter_level")
    if (not pp_ready and (type(level) is not int or level < 1)) or pp.get("faulted") or pp.get("compiled") is False:
        # No implicit UI work and no need for a controller grant on a missing meter.
        current = audit()
        if (may_prepare and current.get("availability_reason") == "big_meter_not_initialized"
                and current.get("vu_present") is True and current.get("big_meter_present") is False
                and current.get("effect_present") is False):
            return _prepare483(s, current, with_channels=with_channels, check_level=True)
        if not current["effect_present"] or not current["native_diagnostics"].get("controller_chain_present"):
            return current
        if pp.get("faulted") or pp.get("compiled") is False:
            return dict(current, availability_reason="meter_controller_read_unavailable")
    # The standard parameter ladder handles a PP1 refusal before any controller call.
    raw = s.native(f"{H3}:{p.wire}")
    if with_channels and _denied_controller459(raw, p):
        # Keep the refusal as an unavailable measurement. No fallback render,
        # controller retry, signal inference or extra observation.
        refusal = {k: raw[k] for k in ("ok", "error", "read_only", "project_touched", "host_calls_this_request",
                                      "writes_performed", "latched", "executed", "mutation_submitted") if k in raw}
        if raw.get("id") is not None:
            refusal["request_id"] = str(raw["id"])
        return dict(project_id=p.id, read_only=True, availability="unavailable",
                    availability_reason=raw["error"], measurement_state="unavailable",
                    native_meter_refusal=refusal, silent=None, explicit_measurement=_main_range_hint(),
                    **dict.fromkeys(LEVELS))
    if _missing_meter(raw, p):
        if may_prepare and raw["error"] == "big_meter_not_initialized" and _fresh483(raw):
            return _prepare483(s, audit, with_channels=with_channels, check_level=False)
        # Preserve the refusal as well as the independently scoped audit.
        # The second read does not call a controller, retry H3 or create a meter.
        out = audit()
        out["native_meter_refusal"] = {k: raw[k] for k in (
            "error", "read_only", "project_touched", "host_calls_this_request", "writes_performed",
            "latched", "executed", "mutation_submitted") if k in raw}
        if raw.get("id") is not None:
            out["native_meter_refusal"]["request_id"] = str(raw["id"])
        return out
    return _frame(s, raw)


def finish(out, frames, interval):
    """Same invocation only. A stopped/frozen/one-shot sample never proves movement."""
    last = frames[-1]
    prior = frames[-2] if len(frames) > 1 else None
    if not prior:
        return
    moved = delta = None
    if (last.get("measurement_state") == "snapshot" and prior.get("measurement_state") in ("snapshot", "no_signal", "awaiting_sample")
            and prior.get("transport_playing") is True and prior.get("request_id") != last.get("request_id")
            and all(prior.get(k) == last.get(k) for k in
                    ("project_id", "source_token", "meter_token", "source_attribution", "transport_recording", "hold_on_stop"))
            and prior.get("main_output", {}).get("channel_id") == last.get("main_output", {}).get("channel_id")
            and all(prior["native_diagnostics"].get(k) == last["native_diagnostics"].get(k)
                    for k in ("output_count", "vu_bus_distinct", "main_output_issue"))
            and last["observation_start_ms"] >= prior["sample_timestamp_ms"]
            and 0 < last["sample_timestamp_ms"] - prior["observation_start_ms"] <= 1500):
        # Retained history (I, LRA, maxima, true peak) may move on its own or be reset.
        moved = any(last[k] is not None and last[k] != prior[k] for k in LEVELS[:2])
        if moved:
            last = dict(last, availability="live", availability_reason=None, measurement_state="live")
        if prior["momentary_lufs"] is not None and last["momentary_lufs"] is not None:
            delta = last["momentary_lufs"] - prior["momentary_lufs"]
    out["master_loudness"] = dict(last, samples_observed=len(frames))
    if "meter_startup" in frames[0]:
        out["master_loudness"]["meter_startup"] = frames[0]["meter_startup"]
    out["witness"] = dict(sample_count=len(frames), sample_interval_ms=interval,
                          live_movement_confirmed=moved is True, channel_meter_moved=None,
                          master_loudness_moved=moved, momentary_lufs_delta=delta)


def compact(answer, master):
    main = answer["main"]
    main.update({k:master[k] for k in (
        "audit_only", "live_lufs_supported", "availability", "availability_reason", "source",
        "meter_source_verified", "selected_channel_verified", "source_attribution", "source_note",
        "measurement_state", "measurement_enabled", "momentary_signal", "history_present",
        "hold_on_stop", "scale_display", "gate_state", "request_id", "sample_timestamp_ms", "timestamp_basis",
        "hint", "native_meter_refusal", "meter_startup") if k in master})
    if master.get("source"):
        for k in LEVELS:
            main[k] = round(master[k], 2) if master.get(k) is not None else None
        if master["availability"] == "live" and "meter_unavailable" in answer:
            answer["meter_unavailable"].pop("main", None)
            if not answer["meter_unavailable"]:
                del answer["meter_unavailable"]
    if master["availability_reason"]:
        answer["master_loudness_issue"] = master["availability_reason"]
    answer["main_explicit_measurement"] = _main_range_hint()
    if "main_output" in master:
        answer["main_output"] = master["main_output"]
