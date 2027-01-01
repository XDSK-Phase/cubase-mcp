"""Optional read-only first page after a verified plugin_load. Never re-send or undo the load."""
from __future__ import annotations

import math

from . import batch_scope, param_display, plugins, target_guard
from .mailbox import BridgeError


def page_size(value):
    if value is True:
        return 256
    if value is None or value is False:
        return None
    if value == "all":  # D156 takeWithParameters: all is still the first page, up to 256.
        return 256
    if type(value) is int and 1 <= value <= 256:
        return value
    raise ValueError("with_parameters accepts false (omit), a page size 1..256, or true/'all' for the first 256.")


def _page(packet, plugin_id, limit, source, *, values16=False):
    """Keep native values, plain units, display text and any skipped SDK rows. No guessed displays."""
    count, rows = packet.get("parameter_count"), packet.get("parameters")
    gaps = packet.get("skipped_rows", [])
    if (type(count) is not int or count < 0 or not isinstance(rows, list) or not isinstance(gaps, list)
            or len(rows) + len(gaps) != min(limit, count)
            or packet.get("skipped_rows_count", len(gaps)) != len(gaps)):
        raise ValueError("Controller returned an incomplete parameter page.")
    n = min(count, limit)
    ids, missing = set(), set()
    numbered, data_rows = [], []
    for gap in gaps:
        i = gap.get("index") if isinstance(gap, dict) else None
        if type(i) is not int or not 0 <= i < n or i in missing or not gap.get("skipped"):
            raise ValueError("Controller did not identify the skipped row.")
        missing.add(i)
    for i, row in zip((i for i in range(n) if i not in missing), rows):
        if not isinstance(row, dict):
            raise ValueError("Controller did not identify a parameter.")
        pid, norm = row.get("id"), row.get("normalized")
        if (type(row.get("index")) is not int or row["index"] != i or type(pid) is not int
                or not 0 <= pid <= 0xffffffff or pid in ids or row.get("known") is not True):
            raise ValueError("The controller returned an inconsistent parameter ID or index.")
        ids.add(pid)
        if values16:
            from . import parameter_data
            if row.get("data") is True and row.get("value_why")==parameter_data.ERROR and norm is None:
                data_rows.append(dict(id=pid,parameter_id=pid,index=i,title=row.get("title"),
                                      normalized=None,data=True,value_why=row.get("data_why") or parameter_data.WHY))
                continue
        if type(norm) not in (int, float) or not math.isfinite(norm) or not 0 <= norm <= 1:
            raise ValueError(f"Invalid normalized value for parameter {pid}.")
        numbered.append({**row,"parameter_id":pid} if values16 else row)
    return {**packet, "plugin_id": plugin_id, "source": source, "offset": 0, "limit": limit,
            "parameters": numbered, "returned": len(numbered), "has_more": n < count,
            "next_offset": n if n < count else None,
            **({"data_parameters": data_rows} if data_rows else {})}


def _metadata(session, project, plugin_id, limit):
    """Older builds with the bindings reader only. Ask for a single page, including hidden rows."""
    reply = plugins.read_plugin_parameters(session, project, plugin_id, 0, limit)
    rows = [{**p, "id": p["parameter_id"], "known": True, "display": None, "normalized_only": True}
            for p in reply["parameters"]]
    gaps = sorted(getattr(getattr(session, "turn", None), "unreadable_rows", ()))
    return _page({"parameters": rows, "parameter_count": reply["parameter_count"],
                  "skipped_rows": [{"index": i, "skipped": "controller_metadata_unreadable"} for i in gaps]},
                 plugin_id, limit, "controller_metadata")


def _read15(studio, plugin_id, limit):
    from .host import active_project
    with studio.mailbox.session() as s, batch_scope.fresh_reads():
        p = active_project(s)
        _, section, slot, node, ctl = plugins._parameter_address(p, plugin_id)
        if not p.supports(param_display.VALUES_OP):
            return _metadata(s, p, plugin_id, limit)
        head = param_display._head(p, plugin_id)
        guard = target_guard.suffix(p, node, ctl)
        cmd = f"{param_display.VALUES_OP}:{head}:ids=all:offset=0:limit={limit}:steps=1"
        r = s.call(cmd + (f":{guard}" if guard else ""))
        if (r.get("operation") != param_display.VALUES_OP or r.get("ok") is not True
                or r.get("read_only") is not True or r.get("target_unchanged") is not True
                or r.get("table_complete") is not True or r.get("setter_called") is not False
                or r.get("section") != section or r.get("slot") != slot or r.get("child") != 0
                or r.get("node_identity_token") != node or r.get("controller_identity_token") != ctl):
            raise BridgeError(r.get("error") or "Loaded instance or controller page changed.", request_id=r.get("id"))
        return _page(r, plugin_id, limit, param_display.VALUES_OP)


def _read16(s, plugin_id, limit):
    from . import host16_values
    from .host16_session import Turn
    # Use the same session, confirmed project, ladder and instance, but no cross-call write or page cache.
    # A read refusal must not turn a completed mutation into a retryable refusal.
    saved = s.turn
    try:
        s.turn = Turn("plugin_parameters_read", plugin_id=plugin_id)
        if not host16_values.enabled(s.only):
            return _metadata(s, s.project, plugin_id, limit)
        with batch_scope.fresh_reads():
            head = param_display._head(s.project, plugin_id)
            r = host16_values.read(s, f"{head}:ids=all:offset=0:limit={limit}:steps=1")
        return _page(r, plugin_id, limit, host16_values.OP, values16=True)
    finally:
        s.turn = saved


def attach(out, limit, *, session16=None, studio15=None):
    """The load's request_id, status and outcome remain the load's. A page has its own receipt."""
    if limit is None or out.get("status") != "applied" or out.get("busy") or out.get("result_unknown"):
        return
    pid = out.get("plugin_id")
    if not pid:
        out["parameter_readback"] = {"status": "unavailable", "reason": "loaded_instance_id_unavailable",
                                     "next": "plugins_read_slots"}
        return
    read = {"tool": "plugin_parameters_read", "plugin_id": pid, "include_hidden": True, "limit": min(200, limit)}
    try:
        page = (_read16(session16, pid, limit) if session16 is not None else _read15(studio15, pid, limit))
        after = out.get("after") if isinstance(out.get("after"), dict) else {}
        expected = after.get("class_id") or out.get("class_id")
        if expected and any(str(page[k]).casefold() != str(expected).casefold()
                            for k in ("class_id", "plugin_class_id") if page.get(k)):
            raise BridgeError("The same controller tokens now identify a different plug-in class.",
                              request_id=page.get("id"))
    except Exception as exc:
        # Only this optional read is caught. No load, retain, restore, guard downgrade or retry is allowed here.
        out["parameter_readback"] = {"status": "unavailable", "error": str(exc),
                                     "note": "The load succeeded. Refresh slots or parameters without repeating the load."}
        if getattr(exc, "request_id", None) is not None:
            out["parameter_readback"]["request_id"] = str(exc.request_id)
        out["parameter_read"] = read
        return
    out["parameters"] = page
    detail = {"status": "partial" if page.get("skipped_rows") else "read",
              "source": page["source"], "returned": page["returned"], "parameter_count": page["parameter_count"]}
    if page.get("data_parameters"):
        detail["data_parameters_count"] = len(page["data_parameters"])
    if page.get("id") is not None:
        detail["request_id"] = str(page["id"])
    out["parameter_readback"] = detail
    if page["has_more"]:
        out["parameter_read"] = {**read, "offset": page["next_offset"]}
    else:
        out.pop("parameter_read", None)
