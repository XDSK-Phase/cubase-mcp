"""Local, create=false inspection of a prospective controller slot.

The ordinary inventory uses the current kCanAutomate bit. An unassigned
Serum controller loses that bit, not the Cubase data living on the ParamID.
Only observe prospective slots on this one instrument, never enable a slot
or create points as a probe. No cache survives an edit.
"""

from copy import deepcopy
from math import isclose
import re
from .synth_ids import IDS
from . import synth_verify


def qualified(studio):
    return hasattr(studio, "_plugin_automation_rw") and hasattr(studio, "mailbox")


def evidence(reply, scope, *, allow_missing=False):
    """Reuse the host owner join, including the second stable scan. No writable ParamID is inferred."""
    from .core.mailbox import BridgeError

    def untrusted(why):
        raise BridgeError(
            "Could not identify the instrument owning this automation slot: " + why,
            request_id=reply.get("id"),
        )

    ctx = reply.get("context") or {}
    p = scope.project
    expected = dict(
        pid=p.pid,
        project_root_token=p.root,
        track_id=scope.channel,
        section=scope.section,
        slot=scope.slot,
        child=0,
        node_identity_token=scope.node,
        controller_identity_token=scope.controller,
        controller_source="formal_Instrument_receiver_standard_IEditController",
    )
    if scope.section != "Instrument" or any(ctx.get(k) != v for k, v in expected.items()):
        untrusted("instrument or project changed")
    if (
        any(
            reply.get(k) is not True
            for k in ("ok", "controlled_page_state_unchanged", "read_only_project", "project_root_unchanged")
        )
        or reply.get("pid") != p.pid
        or reply.get("thread") != p.thread
    ):
        untrusted(reply.get("error") or "unstable observation")
    if allow_missing and reply.get("parameter_owner_key_observation") is None and not reply.get("error"):
        return None
    row = reply.get("parameter_owner_key_observation") or {}
    key = scope.parameter_id
    if row.get("parameter_id") != key or row.get("lookup_create") is not False:
        untrusted("no read-only observation for this parameter")
    answer = dict(parameter_id=key, request_id=str(reply.get("id")), status="unknown", point_count=None)
    if not all(
        row.get(k) is True
        for k in ("unchanged", "constructor_binding_crossjoin", "owner_key_lookup_verified")
    ):
        return dict(answer, reason=row.get("status") or "owner_unverified")
    if row.get("existing_lane_present") is False:
        return dict(answer, status="absent", point_count=0)
    frame = row.get("stored_point_frame") or {}
    if not (
        row.get("existing_lane_present") is True
        and row.get("association_verified") is True
        and row.get("typed_lane_role_verified") is True
        and row.get("stored_points_read") is True
        and all(frame.get(k) is True for k in ("complete", "read_only", "project_history_unchanged"))
        and type(frame.get("observed_count")) is int
        and frame["observed_count"] >= 0
        and isinstance(frame.get("points"), list)
        and len(frame["points"]) == frame["observed_count"]
    ):
        return dict(answer, status="existing_unknown", reason="point_frame_unavailable")
    count = frame["observed_count"]
    return dict(
        answer,
        status="written" if count else "empty",
        point_count=count,
        owner_frame_sha256=synth_verify.digest([row.get("lane_canonical"), frame]),
    )


def read(studio, pid, keys, cp=None, *, need_rw=False):
    if (here := getattr(studio, "_stored_lanes16", None)) is not None:
        return here(pid, keys, cp, need_rw)
    if not keys or not qualified(studio):
        return {}, None
    from .core.automation import _plugin_scope
    from .core.host import active_project
    from .core.batch_scope import fresh_reads

    rows = {}
    with fresh_reads(), studio.mailbox.session() as session:
        project = active_project(session)
        rw = studio._plugin_automation_rw(session, project, pid) if need_rw else None
        if rw is not None and rw.get("read") is False:
            return {}, rw
        for key in sorted(set(keys)):
            if cp:
                cp()
            scope = _plugin_scope(project, pid, key)
            reply = session.call(scope.binding_wire)
            rows[key] = evidence(reply, scope)
    return rows, rw


def same_rack(before, after, ref):
    items = [q for q in before.get("fx", []) if q.get("ref") == ref]
    if len(items) != 1 or items[0].get("bus") is None:
        return False

    def rack(s):
        return [q for q in s.get("fx", []) if q.get("bus") == items[0]["bus"]]

    return rack(before) == rack(after)


def controls(state):
    return {
        q["parameter_id"]: q for q in state.get("fx_automation", []) if q.get("parameter_id") is not None
    }


def explicit(e):
    if e.get("parameter_id") is not None or e.get("slot") is not None:
        return True
    return False


def auto_targets(receipt, edits):
    """Only numbers the allocator chose. Explicit user assignments can re-use a hidden lane."""
    candidates = set()
    for event in receipt.get("fx_automation_changes", []):
        pid = event.get("parameter_id")
        if pid is None:
            continue
        action = event.get("action")
        if action == "changed_bus":
            candidates.add(pid)
        elif action in ("exposed", "reassigned"):
            e = edits[event["edit"]]
            named = e.get("expose")
            if (
                explicit(e)
                or isinstance(named, dict)
                and named.get(event.get("target", "").rsplit(".", 1)[-1]) is not None
            ):
                candidates.discard(pid)
            else:
                candidates.add(pid)
    return candidates


def prepare_serum(studio, pid, cp, pre, prior, start, edits, edit):
    """Plan once in memory. If a chosen 'empty' slot is already carrying points,
    exclude precisely that ID and re-plan from the pristine input before any load.
    Each repeat adds at least one previously unreserved slot. No host retry.
    """
    visible = {row["parameter_id"]: row.get("point_count") for row in pre["automated_parameters"]}
    protected = {key for key, n in visible.items() if n != 0}
    evidence_map = {}
    skipped = set()
    old = controls(prior)
    while True:
        draft = deepcopy(start)
        receipt = edit(draft, edits, protected=protected.copy())
        from .synth_proxy import review

        final = controls(dict(fx_automation=review(draft)))
        changed = set(final).symmetric_difference(old)
        needed = {k for k in changed if k not in evidence_map and (k not in old or visible.get(k) != 0)}
        checked, _ = read(studio, pid, needed, cp)
        evidence_map.update(checked)
        auto = auto_targets(receipt, edits) & (set(final) - set(old))
        occupied = {
            key
            for key in auto - protected
            if key in evidence_map and evidence_map[key]["status"] in ("written", "existing_unknown")
        }
        if not occupied:
            break
        protected.update(occupied)
        skipped.update(occupied)
    if skipped:
        receipt["preserved_dormant_ids"] = sorted(skipped)
    return draft, receipt, evidence_map


def static_targets(prior, expected):
    """Published FX plus the measured 2.0.20 ENV, Macro, LFO and Filter families."""
    if prior.get("version") != "2.0.20" or expected.get("version") != "2.0.20":
        return {}
    targets = {}
    bx = {q["ref"]: q for q in prior.get("fx", [])}
    ax = {q["ref"]: q for q in expected.get("fx", [])}
    before, after = controls(prior), controls(expected)
    for key, link in after.items():
        old = before.get(key)
        if not old or not link.get("resolved") or not old.get("resolved"):
            continue
        if (old.get("type"), old.get("param")) != (link.get("type"), link.get("param")):
            continue
        if bx[old["ref"]]["params"].get(old["param"]) != ax[link["ref"]]["params"].get(link["param"]):
            targets[key] = link["target"]
    for name, post in expected.get("modules", {}).items():
        m = re.fullmatch(r"(Env|Macro|VoiceFilter|LFO)([0-9]+)", name)
        if not m:
            continue
        kind = m[1]
        ix = int(m[2])
        base = {"Env": 3000000, "Macro": 7000000, "VoiceFilter": 2000000, "LFO": 4000000}[kind] + ix * 1000
        after = post.get("params", {})
        before = prior.get("modules", {}).get(name, {}).get("params", {})
        for prop in before.keys() | after.keys():
            index = IDS.get(kind + ":" + prop)
            if index is not None and before.get(prop) != after.get(prop):
                targets[base + index] = f"{kind} {ix + 1}.{prop.removeprefix('kParam')}"
    return targets


def static_advice(studio, pid, cp, prior, expected, r):
    targets = static_targets(prior, expected)
    if not targets:
        return
    if "lanes_before" in r:
        inv = r["lanes_before"]
        rw = inv.get("automation_read_write")
        rows = {row["parameter_id"]: row for row in inv.get("automated_parameters", [])}
    else:
        quick = getattr(type(studio), "_synth_priority312", None)
        seen = quick(studio, pid, targets, cp) if quick and len(targets) > 1 else NotImplemented
        rows, rw = read(studio, pid, targets, cp, need_rw=True) if seen is NotImplemented else seen
    if (rw or {}).get("read") is not True:
        return
    conflicts = [
        dict(parameter_id=key, target=targets[key], point_count=rows[key]["point_count"])
        for key in sorted(targets)
        if key in rows and (rows[key].get("point_count") or 0) > 0
    ]
    if conflicts:
        r["automation_priority"] = dict(
            read=True,
            controls=conflicts,
            host_points_edited=False,
            hint="Playback follows the existing curve. For a playback change, edit its points at the requested position. R/W was left untouched.",
        )


def _read_target(state, key, target):
    if target.startswith("fx:"):
        link = controls(state).get(key, {})
        if not link.get("resolved") or link["target"] != target:
            return None, None
        mod = next(
            (e for e in state.get("fx", []) if e["ref"] == link["ref"] and e["type"] == link["type"]), {}
        )
        return mod.get("params", {}).get(link["param"]), None
    m = re.fullmatch(r"(Env|Macro|LFO|VoiceFilter) (\d+)\.(.+)", target)
    if not m:
        return None, None
    mod = state.get("modules", {}).get(m[1] + str(int(m[2]) - 1), {})
    return mod.get("params", {}).get("kParam" + m[3]), mod.get("milliseconds", {}).get(m[3])


def static_result(priority, expected, actual, published):
    """Never substitute the serialized base value for the controller readback or vice versa."""
    if not priority:
        return
    hosts = {q["parameter_id"]: q for q in published}
    for row in priority["controls"]:
        key = row["parameter_id"]
        a, ms = _read_target(expected, key, row["target"])
        b, observed_ms = _read_target(actual, key, row["target"])
        match = None
        if a is not None and b is not None:
            if type(a) in (int, float) and type(b) in (int, float):
                match = isclose(a, b, rel_tol=1e-6, abs_tol=1e-8)
            else:
                match = a == b
        row.update(requested_plain=a, observed_plain=b, component_matches=match)
        if ms is not None or observed_ms is not None:
            row.update(requested_milliseconds=ms, observed_milliseconds=observed_ms)
        if key in hosts:
            h = hosts[key]
            row.update(host_status=h.get("host_status"), host=h.get("host"))


def reconcile(studio, pid, cp, r, prior, actual, checked):
    """Do not equate an invisible parameter or a newly bound lane with erased or moved points."""
    report = r.get("automation_report", {})
    after = controls(actual)
    old = controls(prior)
    issues = []
    dropped = set(old) - set(after)
    appeared = set(after) - set(old)
    touched = dropped | appeared
    if touched:
        observations = checked or {}
        after_evidence, _ = read(
            studio,
            pid,
            {
                k
                for k in touched
                if observations.get(k, {}).get("status") == "written"
                or k in dropped
                and k not in observations
            },
            cp,
        )
        for row in report.get("curves", []):
            k = row["parameter_id"]
            if k not in touched:
                continue
            a, b = observations.get(k), after_evidence.get(k)
            if a and b and "owner_frame_sha256" in a:
                row["owner_frame_match"] = a["owner_frame_sha256"] == b.get("owner_frame_sha256")
                row["owner_point_count"] = b.get("point_count")
            if k in appeared and row.get("visibility") == "now_reported":
                row["slot_notice"] = "A previously hidden host curve is now exposed. Check its destination."
                if a and a.get("status") == "written":
                    issues.append("existing_curve_exposed")
            if k in dropped:
                prev = old[k]
                if prev.get("target"):
                    row["original_slot"] = dict(op="expose", target=prev["target"], slot=prev["slot"])
                    row["original_slot_scope"] = (
                        "Only after restoring the original FX to its original address. A snapshot also restores its assignment."
                    )
                if b:
                    row["stored_after"] = b.get("status")
                    if b.get("status") != "written" and row.get("before_count"):
                        issues.append("detached_curve_not_verified")
    bad = [
        q["parameter_id"]
        for q in r.get("fx_controls", [])
        if q.get("host_status")
        in ("title_mismatch", "not_returned", "host_title_mismatch", "title_unavailable")
    ]
    if bad:
        issues.append("fx_host_titles_need_review")
        report["host_titles_unconfirmed"] = bad
    if issues:
        r["automation_check"] = "review_needed"
        report["reasons"] = list(dict.fromkeys(report.get("reasons", []) + issues))
        r["automation_report"] = report


def _control_paths313(cid, expected, actual, key, destination, by_id):
    """Only use existing measured bindings, never infer a target from a title."""
    from .synth_codec import SERUM, VITAL, PP
    from .synth_vital_lanes import MACRO_KEYS

    if cid == SERUM:
        name = by_id.get(key, "")
        m = re.fullmatch(r"(Env|LFO|VoiceFilter|Macro) ([1-9][0-9]*)\.(\w+)", name)
        if not m:
            return
        module = m[1] + str(int(m[2]) - 1)
        if m[1] == "Macro":
            if destination.get("macro") != int(m[2]):
                return
        elif (destination.get("scope") != "fixed_serum_parameter"
              or destination.get("module") != module or destination.get("parameter_id") != key):
            return
        root = ("modules", module)
        return name, (*root, "params", "kParam" + m[3])
    if (cid == VITAL and expected.get("version") == actual.get("version") == "1.5.5"
            and destination.get("scope") == "fixed_vital_parameters"):
        from .synth_envelopes import VITAL_SUSTAIN_IDS
        if key in VITAL_SUSTAIN_IDS:
            n = VITAL_SUSTAIN_IDS.index(key) + 1
            return f"Env {n}.Sustain", ("params", f"env_{n}_sustain")
    if (cid == VITAL and expected.get("version") == actual.get("version") == "1.5.5"
            and key in MACRO_KEYS and destination.get("scope") == "vital_macro"
            and destination.get("macro") == MACRO_KEYS[key]):
        n = MACRO_KEYS[key]
        return f"Macro {n}", ("params", f"macro_control_{n}")
    if (cid == PP and 427 <= key <= 434 and destination.get("scope") == "fixed_phase_plant_macro"
            and destination.get("macro") == key - 426):
        return f"Macro {key - 426}", ("macros", key - 427, "value")


def _same_scalar313(a, b):
    from math import isfinite
    return (type(a) in (int, float) and type(b) in (int, float) and isfinite(a) and isfinite(b)
            and isclose(a, b, rel_tol=1e-6, abs_tol=1e-7))  # synth_patch.diff


def _alias313(cid, parts, expected, actual):
    """A UI-friendly path is related only if both values can be derived."""
    from .synth_codec import SERUM, VITAL
    if cid == VITAL and parts[-1].startswith("macro_control_"):
        return ("macro_values", parts[-1]), lambda s: s["params"][parts[-1]]
    if cid != SERUM:
        return
    mod, prop = parts[1], parts[-1].removeprefix("kParam")
    root = ("modules", mod)
    a, b = (s["modules"][mod]["params"] for s in (expected, actual))
    if mod.startswith("VoiceFilter") and prop == "Freq":
        from . import synth_tone
        tag = a.get("kParamType")
        if tag in synth_tone.FILTER_NAMES and tag == b.get("kParamType"):
            return ("filters", str(1 + int(mod[11:])), "nominal_hz"), lambda s: synth_tone.hertz(
                tag, s["modules"][mod]["params"]["kParamFreq"])
        return
    if not mod.startswith(("Env", "LFO")):
        return
    from . import synth_clock
    kind = mod[:3]
    def labels(s):
        return synth_clock.time_labels(kind, s["modules"][mod]["params"], mod, verified=True)
    first = labels(expected)
    if first.get("beat_sync") != labels(actual).get("beat_sync"):
        return
    if prop == "Rate" and kind == "LFO":
        unit = "division" if first["beat_sync"] else "hz"
        return (*root, unit), lambda s: labels(s)[unit]
    unit = "divisions" if first["beat_sync"] else "milliseconds"
    if prop in first.get(unit, {}):
        return (*root, unit, prop), lambda s: labels(s)[unit][prop]


def _display313(r, key):
    page = r.get("instance_display")
    if not isinstance(page, dict) or page.get("plugin_id") != r["instance"].get("plugin_id"):
        return
    params = page.get("parameters")
    if isinstance(params, list):
        rows = [q for q in params if isinstance(q, dict) and q.get("parameter_id") == key]
        if len(rows) == 1:
            return {k: rows[0][k] for k in ("normalized", "plain", "units", "display") if k in rows[0]}


def _held_controls313(cid, prior, expected, actual, r, differences):
    """Prove the *location* of every difference, not a cause or an audio result."""
    pre, post = r["lanes_before"], r["lanes_after"]
    inst = r["instance"]
    for inv in (pre, post):
        rw = inv.get("automation_read_write") or {}
        if (rw.get("read") is not True or rw.get("track_id") != inst["track"]
                or rw.get("channel_join") == "unconfirmed"):
            return
        ch = rw.get("mixer_channel_id") or rw.get("channel_id")
        if ch and ch != inst["track"] and not inst["plugin_id"].startswith(ch + "."):
            return

    report = r["automation_report"]
    if report.get("host_points_edited") is not False:
        return
    pending = {d["path"]: d for d in differences}
    if len(pending) != len(differences) or any(set(d) != {"path", "expected", "actual"} for d in differences):
        return
    def read(state, parts):
        for part in parts:
            state = state[part]
        return state

    from .synth_codec import SERUM
    by_id = static_targets(expected, actual) if cid == SERUM else {}
    held = []
    for row in report["curves"]:
        key, dst = row.get("parameter_id"), row.get("destination") or {}
        if (type(key) is not int or dst.get("verified") is not True
                or row.get("points_match") is not True or row.get("identity_match") is not True
                or any(row.get(k) is not True for k in ("attachment_match", "parameter_identity_match", "value_domain_match"))):
            continue
        curve = pre.get("curves", {}).get(str(key)) or {}
        count = curve.get("count")
        if (type(count) is not int or count <= 0 or not curve.get("point_sha256")
                or curve != post.get("curves", {}).get(str(key))):
            continue
        linked = _control_paths313(cid, expected, actual, key, dst, by_id)
        if not linked:
            continue
        name, parts = linked
        path = "/" + "/".join(map(str, parts))
        if path not in pending:
            continue
        d = pending.pop(path)
        old, want, observed = (read(state, parts) for state in (prior, expected, actual))
        if (not _same_scalar313(old, observed) or _same_scalar313(want, observed)
                or not _same_scalar313(want, d["expected"]) or not _same_scalar313(observed, d["actual"])):
            return
        item = dict(parameter_id=key, target=name, point_count=count, requested_plain=want,
                    component_before=old, component_after=observed, paths=[path])
        if name.endswith(".Sustain") and not (0 <= want <= 1 and 0 <= observed <= 1):
            return  # clamping is another possible explanation
        alias = _alias313(cid, parts, expected, actual)
        if alias and (unit := "/" + "/".join(alias[0])) in pending:
            a = pending.pop(unit)
            for value, source in (("expected", expected), ("actual", actual)):
                calculated = alias[1](source)
                if (a[value] != calculated if isinstance(calculated, str)
                        else not _same_scalar313(a[value], calculated)):
                    return
            if alias[0][-2] == "milliseconds":
                item.update(requested_ms=a["expected"], component_after_ms=a["actual"])
            item["paths"].append(unit)
        if panel := _display313(r, key):
            item["controller_observation"] = panel
        held.append(item)
    if held and not pending:
        return held


def held_readback313(cid, prior, expected, actual, r, differences, changed_after_load):
    """Use an existing, settled native result and both fresh lane inventories.
    Missing evidence only leaves the old readback status; it never gates a request.
    """
    try:
        native = r["native"]
        v = native["verification"]
        saved = r["after"]
        before = r["before"]
        ps = native.get("plugin_state") or {}
        if (not differences or native.get("receipt_pending") is not False
                or (r.get("edit") or {}).get("range_warnings")
                or native.get("failed_stage") or native.get("settlement_error")
                or (native.get("parameter_cache_refresh") or {}).get("unknown")
                or v.get("sdk_setters_ok") is not True or v.get("independent_readback_attempted") is not True
                or v.get("component_changed_from_original") is not True
                or ps.get("state_unstable") or ps.get("preset_controller_chunk_ignored")
                or ps.get("controller_setComponentState_not_supported")
                or before.get("state_unstable") or saved.get("state_unstable") is not False
                or not saved.get("component_sha256") or before.get("component_sha256") == saved["component_sha256"]):
            return
        observed = v.get("observed_component_sha256")
        if observed is not None and saved["component_sha256"] != observed:
            return  # further change between settlement and the fresh component
        if changed_after_load:
            if (not observed or v.get("independent_readback_matches") is not False
                    or not v.get("applied_component_sha256")
                    or v["applied_component_sha256"] in (observed, before.get("component_sha256"))):
                return
        elif native.get("status") not in ("applied", "loaded") or v.get("independent_readback_matches") is not True:
            return
        controls = _held_controls313(cid, prior, expected, actual, r, differences)
        if controls:
            return dict(controls=controls, read_enabled=True, component_matches_request=False,
                        differences=len(differences), host_points_edited=False,
                        basis="Only these assigned controls differ. Their component values match the pre-load snapshot with Read on and unchanged curves. The controller display may differ. No attribution to a specific gesture or sound.")
    except (LookupError, ValueError, TypeError, AttributeError, OverflowError):
        return
