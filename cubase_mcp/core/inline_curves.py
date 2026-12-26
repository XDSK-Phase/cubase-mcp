"""A new point and its shape share the original native point transaction."""
from struct import pack


def supported(project):
    return getattr(project, "supports", lambda _: False)("automation_points_inline_curves_v1") is True


def mixed(project):
    return getattr(project, "supports", lambda _: False)("automation_mixed_curves_v1") is True


def suffix(shape, xyw):
    if not shape:
        return ""
    if shape == "bezier":
        return "~1," + ",".join(format(float(x), ".17g") for x in xyw)
    if shape in ("linear", "ramp"):
        return "~0"
    if shape in ("step", "hold"):
        return "~2"
    raise ValueError("Unknown automation shape.")


def matches(row, shape, xyw):
    desired = {"hold": "step", "ramp": "linear"}.get(shape, shape)
    if row.get("curve_shape") != desired:
        return False
    if xyw is None:
        return True
    values = row.get("shape_xyw") or row.get("shape_parameters")
    return bool(values and len(values) == 3 and pack(">fff", *xyw) == pack(">fff", *values))


def annotate(out, plan, actual, *, source="inline_insert_readback"):
    out["curves_in_point_transaction"] = True
    out["curve_frame_confirmed"] = True
    receipts = out["curves_applied"] = []
    for shape, xyw, pid in plan:
        row = actual.get(pid) or {}
        ok = matches(row, shape, xyw)
        receipts.append(dict(status="applied" if ok else "incomplete", point_id=pid,
                             source=source, requested_shape=shape,
                             curve_shape=row.get("curve_shape"), shape_xyw=row.get("shape_xyw", row.get("shape_parameters"))))
        if not ok:
            out.update(status="incomplete", curve_frame_confirmed=False, automatic_retry_allowed=False,
                       error="Point transaction applied, but the returned shape did not match. No repeat edit sent.")
