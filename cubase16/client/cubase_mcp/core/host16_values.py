"""Cubase 16 PP1 values. Scope every SDK read to an existing target. Never send a setter to discover a display."""
from __future__ import annotations

import math
import re
import struct
from . import parameter_data
from .mailbox import BridgeError

OP = "inspect_plugin_parameter_values"
_SECTIONS = {"instrument": "Instrument", "insert": "Inserts", "strip": "Strips", "modulator": "Modulators"}
_NOT_ONE_READABLE_ROW = ("parameter_info_unavailable","duplicate_parameter_id_in_controller","invalid_parameter_info_utf16")


def enabled(only):
    flags = (only.status.get("read_chain") or {}).get("plugin_features")
    return isinstance(flags,dict) and flags.get("sdk_values_v1") is True


def _bad(why):
    return BridgeError(f"Cubase 16 plug-in instance changed or {why}. Refresh plugins_read_slots.",
                       outcome="not_submitted")


def _normal(x):
    return type(x) in (int,float) and math.isfinite(x) and 0 <= x <= 1


def _form(text):
    pid,_,bits = text.partition("@")
    if not pid.isdecimal() or not re.fullmatch("[0-9a-f]{8}",bits):
        raise _bad("invalid format target")
    value = struct.unpack(">f",bytes.fromhex(bits))[0]
    if not _normal(value):
        raise _bad("invalid normalized format target")
    return int(pid),value


def _request(s, rest, *, instrument=""):
    from ..facade import _PLUGIN_ID_RE
    p = s.project
    parsed = _PLUGIN_ID_RE.fullmatch(s.turn.plugin_id or "")
    if not parsed or parsed["kind"] not in _SECTIONS or not parsed["ch"].startswith(p.id+"."):
        raise _bad("the current slot ID is unavailable")
    native = parsed["ch"][len(p.id)+1:]
    if not re.fullmatch(r"[0-9a-f]+-[0-9]+",native):
        raise _bad("a channel epoch and serial are required")
    kind, slot = parsed["kind"], int(parsed["slot"])
    section = _SECTIONS[kind]
    if instrument:
        from .host16_instrument_values import route
        if instrument not in ("read", "lane", "table") or not route(
                s, s.turn.plugin_id, lane=instrument=="lane", table=instrument=="table"):
            raise _bad("the scoped instrument SDK read is unavailable")
    else:
        s._plugin_slot(section,slot)
    head = f"{native}:section={section}:slot={slot}:child=0:"
    if not rest.startswith(head):
        raise _bad("address differs from the selected instance")
    fields = {}
    for word in rest[len(head):].split(":"):
        k,_,v = word.partition("=")
        if k in fields or k not in {"ids","parse","format","steps","limit","offset"} or not v:
            raise _bad("invalid parameter values request")
        fields[k]=v
    ids = fields.get("ids","").split(",")
    page = None
    if ids==["all"]:
        first,limit = fields.get("offset","0"),fields.get("limit","64")
        if not first.isdecimal() or not limit.isdecimal() or not int(limit):
            raise _bad("invalid parameter page")
        wanted,page = None,(int(first),int(limit))
    elif not all(pid.isdecimal() for pid in ids) or "limit" in fields or "offset" in fields:
        raise _bad("invalid ID list")
    else:
        wanted = list(map(int,ids))
    formats = [_form(q) for q in fields["format"].split(",")] if "format" in fields else []
    parses = []
    if "parse" in fields:
        for q in fields["parse"].split(","):
            pid,_,value=q.partition("@")
            if not pid.isdecimal() or re.fullmatch("(?:[0-9a-f]{4}){1,63}",value) is None:
                raise _bad("invalid display value request")
            parses.append(int(pid))
    if (fields.get("steps","1")!="1" or wanted is not None and
            any(k not in wanted for k in [*parses,*(k for k,v in formats)])):
        raise _bad("invalid display target")
    guard = f"{p.wire}:node={parsed['node']}:controller={parsed['ctrl']}"
    if instrument:
        if instrument == "table":
            if page is not None and (page[1] > 256 or formats or parses):
                raise _bad("unexpected instrument page or conversion request")
        elif (not {"ids"} <= set(fields) <= ({"ids", "format"} if instrument=="lane" else {"ids"}) or not wanted
                or (instrument=="lane" and len(wanted)!=1)):
            raise _bad("the instrument operation accepts explicit parameter IDs only")
        guard += f":instrument_{instrument}=1"
    return f"{OP}:{rest}:{guard}",parsed,native,wanted,formats,parses,page


def read(s,rest,*,writes=False,instrument="", metadata_only=False):
    if writes or not enabled(s.only):
        raise _bad("no verified read-only SDK operation")
    if not instrument and ":section=Instrument:" in rest and s.turn.tool in ("plugin_parameters_read","plugin_parameters_set"):
        from .host16_instrument_values import tables
        if tables(s.only):
            instrument = "table"
    command, parsed, native, wanted, formats, parses, page = _request(s,rest,instrument=instrument)
    lite = False
    if metadata_only:
        if (instrument != "table" or page is None or formats or parses or ":steps=" in rest):
            raise _bad("only SDK metadata pages can defer display conversion")
        flags = (s.only.status.get("read_chain") or {}).get("plugin_features") or {}
        lite = flags.get("instrument_sdk_metadata_v1") is True
        if lite:
            command += ":metadata_only=1"
    table = s.ladder.table().raw
    if table.get("pid", s.project.pid) != s.project.pid or table.get("thread", s.project.thread) != s.project.thread:
        raise _bad("the operation table belongs to another host")
    # op_levels.hpp declares the normal SDK read. lane_rows.inc appends distinct
    # instrument ID, lane and audit forms under the same operation. Never pick
    # a privileged/audit row as a substitute or depend on declaration order.
    levels = table.get("operation_levels") or ()
    rows = [q for q in levels if isinstance(q, dict) and q.get("operation") == OP]
    form = {"": None, "read": "instrument_read=1", "lane": "instrument_lane=1 (one ID)",
            "table": "instrument_table=1"}[instrument]
    if instrument in ("read", "lane") and len(rows) == 1 and rows[0].get("form") is None:
        # Older single-form tables. _request has already required the specific
        # instrument feature, owner and ID restrictions for the scoped wire.
        form = None
    matches = [q for q in rows if q.get("form") == form]
    row = matches[0] if len(matches) == 1 else {}
    if (row.get("refused") or type(row.get("level")) is not int or row["level"] != 1
            or row.get("switch") != "set_plugin_parameter_level"):
        detail = row.get("refused") or ("missing or ambiguous declaration" if len(matches) != 1 else "invalid declaration")
        error = BridgeError(f"Cubase 16 {OP} ({form or 'default'}) unavailable: {detail}. Nothing was submitted.",
                            outcome="not_submitted")
        error.sdk_read_not_dispatched = True
        raise error
    result = s.native(command)
    # A contradictory SDK envelope must not seed the pre-write witness, the data cache or a new display.
    if isinstance(result, dict) and getattr(s.turn, "tool", None) in ("plugin_parameters_set", "automation_edit"):
        from .host16_outcomes import uncertain
        moved = result.get("active_project_changed") is True
        if moved or uncertain(result):
            after = s.turn.tool == "plugin_parameters_set" and bool(getattr(s.turn, "parameter_receipts", None))
            why = "The active project changed" if moved else "The SDK parameter read was inconclusive"
            if after:
                why += " during readback. Keep the recorded setter results. Do not replay the edit."
                s.turn.hold(OP, {"id": result.get("id"), "error": why,
                                 "post_read_unknown": True, "active_project_changed": moved})
            raise BridgeError(why, request_id=result.get("id"), outcome="unknown" if after else "not_submitted")
    p = s.project
    if isinstance(result,dict) and result.get("ok") is False and result.get("error") in _NOT_ONE_READABLE_ROW:
        bad = result.get("unreadable_parameter_rows")
        raise BridgeError(f"{result['error']}: the plug-in does not give one readable row for a requested parameter ID."
                          + (f" It did not answer for {bad} of its rows." if bad else "") + " Nothing was written.",
                          outcome="not_submitted",request_id=result.get("id"))
    slot,kind = int(parsed["slot"]),parsed["kind"]
    if (not isinstance(result,dict) or result.get("ok") is not True
            or result.get("operation")!=OP or result.get("read_only") is not True
            or result.get("same_instance_verified") is not True or result.get("active_root")!=p.root
            or result.get("pid")!=p.pid or result.get("thread")!=p.thread
            or result.get("plugin_kind")!=kind
            or result.get("node_identity_token")!=parsed["node"]
            or result.get("controller_identity_token")!=parsed["ctrl"]
            or result.get("channel_serial")!=int(native.rpartition("-")[2])
            or result.get("channel_epoch")!=native.partition("-")[0]
            or result.get("section")!=_SECTIONS[kind]
            or kind in ("strip","modulator") and type(result.get("slot_index")) is not int
            or result.get("probed") is not False or result.get("setter_called") is True
            or result.get("slot_index") not in ((None,0) if kind=="instrument" else (slot,))
            or result.get("requested_rows_complete") is not True
            or wanted is not None and result.get("table_complete") is not True
            or type(result.get("parameter_count")) is not int or result["parameter_count"]<0
            or result.get("write_attempted") or result.get("setter_calls")):
        if kind=="strip":
            raise BridgeError(f"Channel Strip instance changed or SDK read was incomplete. "
                              f"Use channel_strip_read(channel='{parsed['ch']}', slot_index={slot}) for the current plugin_id.",
                              request_id=result.get("id") if isinstance(result, dict) else None,
                              outcome="not_submitted")
        raise _bad("incomplete SDK read or controller identity")
    params = result.get("parameters")
    if not isinstance(params,list) or any(not isinstance(q,dict) or type(q.get("id")) is not int for q in params):
        raise _bad("invalid parameter table")
    ids = [q["id"] for q in params]
    skipped = {q.get("index") for q in result.get("skipped_rows") or () if isinstance(q,dict)}   # rows the plug-in did not answer for
    # The controller owns parameter IDs. Order and multiplicity of an explicit query are meaningful.
    if (wanted is not None and ids!=wanted
            or page is not None and (len(ids)!=len(set(ids)) or
                [q.get("index") for q in params]!=[i for i in range(page[0],min(page[0]+page[1],result["parameter_count"]))
                                                   if i not in skipped])
            or any(q.get("known") and q.get("value_why") != parameter_data.ERROR and not _normal(q.get("normalized")) for q in params)):
        raise _bad("the requested values are incomplete or ambiguous")
    from .host16_modulator_data import mark
    mark(s, parsed[0], params)
    for q in params:
        # SDK format success is integer zero. False and 0.0 compare equal to zero in Python.
        if q.get("display_result") == 0 and type(q["display_result"]) is not int:
            q["display"] = None
        if q.get("known") and (q.get("value_why") == parameter_data.ERROR or parameter_data.is_data(q.get("normalized"))):
            q.update(normalized=None, display=None, data=True, value_why=parameter_data.ERROR)
            parameter_data.note(s.turn, parsed[0], q, q.get("data_why") or parameter_data.WHY)
        elif q.get("known"):
            parameter_data.numeric(s.turn, parsed[0], q["id"], q.get("normalized"))
    replies, converted = result.get("formats") or [],result.get("parses") or []
    if (not isinstance(replies,list) or len(replies)!=len(formats) or not isinstance(converted,list)
            or any(not isinstance(row,dict) for row in converted) or [row.get("id") for row in converted]!=parses):
        raise _bad("the requested display conversions are incomplete")
    for (pid,value), row in zip(formats,replies):
        if (not isinstance(row,dict) or row.get("id")!=pid or not _normal(row.get("normalized"))
                or abs(row["normalized"]-value)>1e-7):
            raise _bad("format target mismatch")
        if (row.get("formatter_ignores_requested_value") or row.get("display_available") is False
                or "display_result" in row and (type(row["display_result"]) is not int or row["display_result"] != 0)):
            row["display"]=None
    tokens = rest.partition(":parse=")[2].partition(":")[0].split(",")
    for i,row in enumerate(converted):
        # A reply may repeat the ID for different point values. Discard a
        # conflicting echo; older controllers need not attach an echo.
        echo = row.get("text")
        wrong_text = False
        if isinstance(echo, str):
            wrong_text = echo.encode("utf-16-be", "surrogatepass").hex() != tokens[i].partition("@")[2]
        if (wrong_text or type(row.get("parse_result")) is not int or row.get("parse_result") != 0
                or not _normal(row.get("normalized"))
                or "display_of_parsed_result" in row and (
                    type(row["display_of_parsed_result"]) is not int or row["display_of_parsed_result"] != 0)
                or row.get("formatter_ignores_requested_value") or row.get("display_of_parsed_available") is not True
                or not isinstance(row.get("display_of_parsed"),str) or not row["display_of_parsed"].strip()):
            # Parsed normalized numbers without a credible target text cannot qualify a display intent.
            if row.get("normalized") is not None:
                row["parser_normalized_unverified"] = row["normalized"]
            row.update(display_of_parsed=None,parse_status="formatter_target_unavailable",parsed=False,
                       normalized=None,display_of_parsed_available=False)
    from .host16_named import check_class
    check_class(parsed[0],result)
    if instrument:
        from .host16_instrument_values import check
        scope = result.get("instrument_read")
        if (not isinstance(scope, dict) or (scope.get("metadata_only") is not True if lite else "metadata_only" in scope)):
            raise _bad("the instrument metadata response does not match the requested SDK mode")
        check(s, result, parsed, lane=instrument=="lane", table=instrument=="table", page=page)
    seen = getattr(s.turn,"unreadable_rows",None)
    if seen is not None:   # told once in the reply of the tool
        seen.update(q["index"] for q in result.get("skipped_rows") or () if isinstance(q,dict) and type(q.get("index")) is int
                    and q.get("skipped")!="duplicate_parameter_id")
    return result
