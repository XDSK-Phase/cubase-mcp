"""Cubase 16 SDK reads by ParamID. No name heuristics, slot scans, probes or cross-call value cache."""
from __future__ import annotations

import re

from . import host16_values as values
from . import param_display
from .mailbox import BridgeError


def parse(query):
    """Reserve only the numeric id: form. A name such as 'ID: Cutoff' remains a name."""
    if not isinstance(query, str):
        return None
    match = re.fullmatch(r"\s*id\s*:\s*([0-9]+(?:\s*,\s*[0-9]+)*)\s*", query, re.I)
    if match is None:
        return None
    out = []
    for text in match[1].split(","):
        digits = text.strip().lstrip("0") or "0"
        if len(digits) > 10 or int(digits) > 0xffffffff:
            raise ValueError("Use VST3 parameter IDs in 0..4294967295, e.g. query='id:2,15'.")
        out.append(int(digits))
    return out


def _fail(detail, reply=None):
    return BridgeError("Cannot verify the Cubase 16 plug-in parameter read. " + detail +
                       " Refresh plugins_read_slots for the current instance.",
                       request_id=reply.get("id") if isinstance(reply, dict) else None, outcome="not_submitted")


def check_read(result):
    """The 16 SDK controller reference belongs to the call. Reject a fault or contradictory receipt."""
    if (not isinstance(result, dict) or result.get("error") is not None or result.get("plugin_fault") is not None
            or result.get("value_source") != "IEditController"
            or type(result.get("plugin_parameter_level")) is not int or result["plugin_parameter_level"] not in (1, 2)
            or type(result.get("plugin_calls")) is not int or result["plugin_calls"] < 1
            or type(result.get("channel_serial")) is not int
            or result.get("slot_index") is not None and type(result["slot_index"]) is not int
            or type(result.get("host_calls_this_request")) is not int or result["host_calls_this_request"] != 0
            or not all(result.get(k) is False for k in ("write_attempted", "setter_called", "writes_performed",
                                                       "project_touched", "project_saved", "probed"))
            or any(result.get(k) for k in ("latched", "faulted", "result_unknown", "mutation_submitted", "setter_calls"))
            or not isinstance(result.get("references"), dict)
            or result["references"].get("acquired") is not True or result["references"].get("released") is not True):
        raise _fail("SDK completion or release is unconfirmed.", result)


def _row(p, count, display):
    if (p.get("known") is not True or type(p.get("index")) is not int or not 0 <= p["index"] < count
            or type(p.get("flags")) is not int or type(p.get("unit_id")) is not int
            or type(p.get("step_count")) is not int or p["step_count"] < 0
            or not isinstance(p.get("title"), str) or not isinstance(p.get("units"), str)
            or not values._normal(p.get("normalized"))):
        raise _fail("Invalid SDK parameter metadata.")
    flags = p["flags"]  # host16_plugin_param_core.hpp: kFlagCanAutomate / kFlagReadOnly / kFlagHidden
    row = {"index": p["index"], "parameter_id": p["id"], "title": p["title"], "units": p["units"],
           "unit_id": p["unit_id"], "step_count": p["step_count"], "normalized": p["normalized"],
           "default_normalized": p.get("default_normalized") if values._normal(p.get("default_normalized")) else None,
           "can_automate": bool(flags & 1), "read_only": bool(flags & 2), "hidden": bool(flags & 16)}
    if display:
        param_display.decorate(row, p)
        for key in ("range_why", "step_labels_why"):
            if p.get(key):
                row[key] = p[key]
    return row


def _detailed_ids(s):
    """The old instrument_read=1 explicitly disallows steps. No probing or trial fallthrough."""
    from .host16_instrument_values import tables
    if not tables(s.only):
        return False
    # Same request's cached ladder, read by values.read in every case. An
    # older server may still expose only the original exact-ID reader.
    rows = [r for r in s.ladder.table().raw.get("operation_levels") or ()
            if isinstance(r, dict) and r.get("operation") == values.OP
            and r.get("form") == "instrument_table=1"]
    return (len(rows) == 1 and not rows[0].get("refused") and type(rows[0].get("level")) is int
            and rows[0]["level"] == 1 and rows[0].get("switch") == "set_plugin_parameter_level")


def by_id(session, plugin_id, requested, *, offset=0, limit=40, include_hidden=False,
          automatable_only=False, display=True, query=""):
    """A single guarded PP1 batch for a normal selection. Paging is over matching IDs in caller order."""
    if type(offset) is not int or offset < 0 or type(limit) is not int or not 1 <= limit <= 200:
        raise ValueError("Use offset >= 0 and 1 <= limit <= 200.")
    if not values.enabled(session.only):
        raise _fail("This bridge has no scoped SDK value read. Search by parameter name.")
    from .host16_instrument_values import route
    session.turn.plugin_id = plugin_id
    scoped_instrument = route(session, plugin_id)
    detailed = scoped_instrument and display and _detailed_ids(session)
    scope = instance_note = None
    observed351 = {}
    previous = 0
    head = param_display._head(session.project, plugin_id)
    all_rows, indices = {}, {}
    count = None
    unique = list(dict.fromkeys(requested))
    # Follow the existing display adapter's 256-ID grouping. Do not trim the selection to one group.
    for first in range(0, len(unique), 256):
        ids = unique[first:first + 256]
        wire = f"{head}:ids=" + ",".join(map(str, ids))
        if scoped_instrument:
            result = (values.read(session, wire + ":steps=1", instrument="table")
                      if detailed else values.read(session, wire, instrument="read"))
            identity = {k: v for k, v in result["instrument_read"].items() if k != "instance_tokens"}
            instance_note = result.get("instance_note") or instance_note
            if (scope is not None and scope != identity) or result["id"] <= previous:
                failure = _fail("The instrument changed between batches.", result)
                if scope is not None and scope != identity:
                    failure.instrument_identity_conflict = True
                raise failure
            # Separate SDK reads form one answer. An instance_note can refer to
            # an earlier public call. Compare only observations in THIS call.
            # An unavailable component is neither a replacement nor evidence
            # that it is safe to forget its last non-null identity.
            tokens351 = result["instrument_read"].get("instance_tokens") or {}
            for key351 in ("controller_wrapper", "component_wrapper", "component"):
                token351 = tokens351.get(key351)
                if token351 is not None and observed351.setdefault(key351, token351) != token351:
                    failure = _fail(f"The instrument {key351} changed between parameter batches.", result)
                    failure.instrument_identity_conflict = True
                    raise failure
            scope, previous = identity, result["id"]
        else:
            result = values.read(session, wire + (":steps=1" if display else ""))
            check_read(result)
        if (type(result.get("metadata_rows_scanned")) is not int
                or result["metadata_rows_scanned"] != result["parameter_count"]
                or count is not None and result["parameter_count"] != count):
            raise _fail("The controller table changed or was incompletely scanned.", result)
        count = result["parameter_count"]
        for raw in result["parameters"]:
            pid = raw["id"]
            if raw.get("known") is False and raw.get("reason") == "parameter_id_not_found":
                all_rows[pid] = (None, raw["reason"])
                continue
            if raw.get("data"):
                from .parameter_data import noted
                all_rows[pid] = (noted(plugin_id, pid), None)
                continue
            item = _row(raw, count, display)
            if item["index"] in indices:
                raise _fail("Two IDs resolved to one SDK index.", result)
            indices[item["index"]] = pid
            why = ("hidden" if item["hidden"] and not include_hidden else
                   "not_automatable" if automatable_only and not item["can_automate"] else None)
            all_rows[pid] = (item, why)
    rows = [all_rows[pid][0] for pid in requested if all_rows[pid][1] is None]
    omitted = [{"parameter_id": pid, "reason": all_rows[pid][1]} for pid in unique if all_rows[pid][1]]
    page = rows[offset:offset+limit]
    result = {"plugin_id": plugin_id, "total_plugin_parameters": count, "matched_count": len(rows),
              "offset": offset, "next_offset": offset+limit if offset+limit < len(rows) else None,
              "parameters": page, "query_match": "exact_parameter_ids_in_request_order"}
    if scope is not None:
        result.update(class_id=scope["class_id"], read_only=True, parameter_scope="exact_id_read_only",
                      readback_scope="SDK_current_values", display_ranges_verified=False)
        if detailed:
            from .host16_instrument_values import hint
            hint(session.only, result)
            # Match param_display.decorate: a current reading is not proof that
            # the controller can describe another position of the same knob.
            shown = sum(bool(row.get("range") or row.get("options")) and row.get("formatter") != "current_only"
                        for row in page)
            result.update(display_ranges_verified=bool(page) and shown == len(page),
                          display_ranges_shown=shown)
    if instance_note:
        result["instance_note"] = instance_note
    if omitted:
        result["unavailable_parameters"] = omitted
    if display:
        result["display_shown"] = sum(param_display.has_text(p.get("display")) for p in page)
        if result["display_shown"] < sum(not p.get("data") for p in page):
            result["display_note"] = "Some parameters have no native display text. Use their normalized value."
        if any(p.get("formatter") == "current_only" for p in page):
            result["formatter_note"] = "Current text only. Use normalized values when target text cannot be verified."
    return result
