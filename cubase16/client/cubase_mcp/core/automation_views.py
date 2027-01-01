"""Automation point projections over verified frames. No mailbox I/O."""
from collections import defaultdict, deque
from math import isfinite


def point_id(p):
    return p.get("point_id", p.get("id"))


def _handles315(p, result):
    if p.get("curve_shape") == "bezier" and "bezier_xyw" not in p:
        # Raw channel rows and instrument/insert rows use different native
        # keys. Never guess missing handles or flatten conflicting values.
        handles = [p[k] for k in ("shape_xyw", "shape_parameters") if p.get(k) is not None]
        if handles and all(
            isinstance(t, (tuple, list)) and len(t) == 3
            and all(type(v) in (float, int) and -3.4028234663852886e38 <= v <= 3.4028234663852886e38 for v in t)
            and tuple(t) == tuple(handles[0]) for t in handles
        ):
            from .automation import validate_automation_curve
            try:
                validate_automation_curve("bezier", tuple(handles[0]))
            except ValueError:
                pass  # Preserve native values without advertising a writable alias.
            else:
                result["bezier_xyw"] = list(handles[0])


def _curve_reply315(p):
    if not isinstance(p, dict):
        return p
    result = dict(p)
    _handles315(p, result)
    if isinstance(p.get("point"), dict):
        result["point"] = aliases(p["point"])
    return result


def aliases(p):
    if not isinstance(p, dict):
        return p
    result = dict(p)
    pid = point_id(p)
    if pid:
        result.setdefault("point_id", pid)
        result.setdefault("id", pid)
    _handles315(p, result)
    if p.get("generic_property_store_token") not in (None, "0"):
        result["editable"] = False
        result["attribute_note"] = "This point carries additional properties. Edit other IDs independently."
    return result


def _time(p):
    return p.get("project_seconds", p.get("context_scalar_time"))


def expose_added(result, before, after, group):
    """Best effort. Use only confirmed new IDs. Don't weaken or strengthen native success criteria."""
    if not any(r.startswith("1,") for r in group) or result.get("added_ids_unavailable"):
        return
    def unknown():
        result.pop("added", None)
        result["added_ids_unavailable"] = True
    if not isinstance(before, list) or not isinstance(after, list):
        return unknown()
    try:
        old, now = {point_id(p) for p in before}, {point_id(p) for p in after}
        if len(old) != len(before) or len(now) != len(after) or not all(old | now):
            return unknown()
        fresh = [p for p in after if point_id(p) not in old]
        rows = [row.split(",")[2] for row in group if row.startswith("1,")]
        deleted = {row.split(",")[1] for row in group if row.startswith("5,")}
        if len(rows) != len(fresh) or old - now != deleted:
            return unknown()
        # In the common all-seconds or all-ticks case APX already proved the stable time order,
        # including equal-time additions. Mixed units need the exact independent coordinates.
        if len({x.endswith("t") for x in rows}) == 1:
            order = sorted(range(len(rows)), key=lambda i: float(rows[i].rstrip("t")))
            ordered = [None] * len(rows)
            for index, p in zip(order, sorted(fresh, key=_time), strict=True):
                ordered[index] = p
        else:
            lookup = defaultdict(deque)
            for p in fresh:
                lookup[("t", p.get("project_tick"))].append(p)
                lookup[("s", _time(p))].append(p)
            ordered = []
            seen = set()
            for raw in rows:
                candidates = lookup[("t" if raw.endswith("t") else "s", float(raw.rstrip("t")))]
                while candidates and point_id(candidates[0]) in seen:
                    candidates.popleft()
                if not candidates or len(candidates) > 1:
                    return unknown()
                ordered.append(candidates.popleft())
                seen.add(point_id(ordered[-1]))
        result.setdefault("added", []).extend(aliases(row) for row in ordered)
    except (KeyError, IndexError, TypeError, AttributeError, ValueError, OverflowError):
        unknown()


def visible_points(result):
    """Only the copies exposed by page(), in time order. Never edit the source rows."""
    if result.get("neighbor_before") is not None:
        yield result["neighbor_before"]
    yield from result["points"]
    if result.get("neighbor_after") is not None:
        yield result["neighbor_after"]


def page(result, start=None, end=None, offset=0, limit=None):
    """Closed time range, then offset/limit. Preserve the original whole-lane revision."""
    if offset < 0 or (limit is not None and limit <= 0):
        raise ValueError("Use offset >= 0 and limit >= 1.")
    if start is not None and end is not None and start > end:
        raise ValueError("Range start must not be after end.")
    if not isinstance(result.get("points"), list):
        if start is not None or end is not None or offset or limit is not None:
            raise ValueError("Point pagination needs one lane. For plug-ins specify parameter_id.")
        return result
    pts = result["points"]
    lo, hi = 0, len(pts)
    if start is not None or end is not None:
        if any(not isinstance(p.get("project_seconds"), (int,float)) or not isfinite(p["project_seconds"]) for p in pts):
            raise ValueError("This frame has no qualified project seconds for every point. Read without a range.")
        if start is not None:
            while lo < hi and pts[lo]["project_seconds"] < start:
                lo += 1
        if end is not None:
            while hi > lo and pts[hi-1]["project_seconds"] > end:
                hi -= 1
    a = min(hi, lo + offset)
    b = hi if limit is None else min(hi, a + limit)
    out = dict(result, points=[aliases(p) for p in pts[a:b]], total_count=len(pts), matched_count=hi-lo,
               returned_count=b-a, offset=offset, truncated=b < hi, next_offset=b-lo if b < hi else None)
    if start is not None or end is not None or offset or limit is not None:
        out["points_scope"] = "page"
        out["revision_scope"] = "whole_lane"
        out["source_points_complete"] = result.get("points_complete", True)
        out["points_complete"] = out["source_points_complete"] and a == 0 and b == len(pts)
        out["neighbor_before"] = aliases(pts[a-1]) if a else None
        out["neighbor_after"] = aliases(pts[b]) if b < len(pts) else None
    return out


def write_view(result, action, receipt="changes", *, point_id_arg=None, point_ids=None):
    """Keep diagnostics, settlement and revision even when the point payload is compressed."""
    if not isinstance(result, dict):
        return result
    out = _curve_reply315(result)
    lane = out.get("lane_created")
    if (out.get("lane_auto_created") or isinstance(lane,dict) and lane.get("status") == "created"
            or action == "ensure_lane" and out.get("status") == "created"):
        out["lane_undo_note"] = ("Cubase Undo of point additions may leave the newly created empty lane. "
                                 "No automatic lane removal was attempted.")
    if out.get("status") == "applied" and action == "delete_points" and point_ids:
        out.setdefault("deleted_point_ids", list(point_ids))
    if out.get("curves_applied") and not out.get("curves_in_point_transaction"):
        out.setdefault("curve_history_note","Additional native curve edits can produce separate Undo steps.")
    if isinstance(out.get("curves_applied"), list):
        out["curves_applied"] = [_curve_reply315(c) for c in out["curves_applied"]]
    pts = out.get("points")
    if isinstance(pts,list):
        by_id = {point_id(p):p for p in pts}
        if out.get("added"):
            out["added"] = [aliases(by_id.get(point_id(p),p)) for p in out["added"]]
        if receipt == "full":
            out["points"] = [aliases(p) for p in pts]
        else:
            changed = set(out.get("changed_point_ids") or [])
            if point_id_arg:
                changed.add(point_id_arg)
            if action == "edit_points" and "requested_count" in out:
                changed.update(by_id)
            out["points"] = [aliases(p) for p in pts if point_id(p) in changed]
            if not out["points"]:
                out.pop("points")
            if action != "edit_points":
                out["lane_point_count"] = len(pts)
            out["points_scope"] = "affected"
    if isinstance(out.get("added"),list):
        out["added"] = [aliases(p) for p in out["added"]]
        out["added_count"] = len(out["added"])
    return compact_points458(out, receipt)


def compact_points458(out, receipt):
    """Only shrink the visible copy. Never remove point IDs from a batch's reference source."""
    if receipt in ("ids","summary"):
        for name in ("added","points"):
            rows = out.pop(name,None)
            if isinstance(rows,list):
                out[name+"_count"] = len(rows)
                if receipt == "ids":
                    out[name+"_ids"] = [point_id(p) for p in rows]
        if receipt == "summary":
            for key in ("deleted_point_ids","changed_point_ids","unchanged_point_ids"):
                if isinstance(out.get(key),list):
                    out[key[:-4]+"_count"] = len(out.pop(key))
    return out
