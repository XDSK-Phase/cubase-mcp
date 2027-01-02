"""Keep Cubase 16's internal pan transport private to the channel-lane writer."""
from __future__ import annotations

from dataclasses import replace
from struct import pack, unpack

from . import host16_values as values
from .automation_edits import AutomationValueEdit, value_edits
from .host16_param_selection import check_read
from .mailbox import BridgeError


class _OptionSource:
    """D156's option resolver needs only parameter_values and read-only format calls."""

    def __init__(self, session, binding):
        self.session = session
        self.binding = binding
        self.metadata = None
        self.option_labels = []

    def observe_option_plans(self, plans):
        # A continuous text plateau may use an unsampled midpoint. Do not
        # pretend its exact label was observed. Private copies re-sample it.
        for plan in plans.values():
            if (isinstance(plan.display, str) and plan.display.strip()
                    and not plan.via.startswith("formatter_label_")):
                source = ("isolated_vst3_controller" if plan.via == "isolated_vst3_display"
                          else "plugin_formatter")
                self.option_labels.append((plan.normalized, plan.display, source))

    def copy_points(self, plugin_id, pid, row, names):
        from .host16_display_copy import resolve_points
        return resolve_points(self.session, plugin_id, pid, row, names, observe=self.observe_option_plans)

    def option_texts(self, project, plugin_id, pid, names):
        """Piggyback distinct physical targets on the metadata call, never move the knob.
        Older instrument lane forms only take explicit IDs or a formatter request.
        """
        from . import param_intent as PI
        from .param_display import _head, _utf16_hex, parameter_values
        if getattr(self.binding, "direct_id", False) and self.binding.slot == "instrument":
            from .host16_instrument_lane import _forms
            if _forms(self.session, True)[1]:
                return parameter_values(self, project, plugin_id, [pid], steps=True), {}
        head = f"{values.OP}:{_head(project, plugin_id)}:ids={pid}"
        tokens, asked, pages = [], [], []
        base = len(head) + len(":parse=:steps=1")
        size = base
        for name in dict.fromkeys(names):
            it = PI.parse_shorthand(str(name))
            q = PI.quantity(str(it.value)) if it.mode == "display" else None
            if not q or not q.dim:
                continue
            try:
                text = PI.parser_text(str(it.value))
                token = f"{pid}@{_utf16_hex(text)}"
            except (ValueError, UnicodeError):
                continue   # the usual forward formatter still accepts this value
            if tokens and size + len(token) + 1 > 7600:
                pages.append((tokens, asked))
                tokens, asked, size = [], [], base
            size += len(token) + 1
            tokens.append(token)
            asked.append((name, text))
        if not tokens:
            return parameter_values(self, project, plugin_id, [pid], steps=True), {}
        pages.append((tokens, asked))
        combined = {}
        for tokens, asked in pages:
            reply = self.call(head + ":parse=" + ",".join(tokens) + ":steps=1")
            # Repeated IDs are intentional. Match only this call's exact input text,
            # then require the response's forward display to confirm the value.
            answers = {name:row for (name, text),row in zip(asked,reply.get("parses") or ())
                       if row.get("text") == text}
            info = reply["parameters"][0]
            # A continuous point stores binary32; a controller may parse to binary64.
            # Only round-trip the distinct candidates whose representation changes.
            # The same wire that carried their longer UTF-16 texts fits the 8-hex targets.
            rounded = {}
            if info.get("data") or info.get("step_count") or PI.current_only(info):
                break  # Resolve option labels once, never parse an entire enum or a data cell.
            if answers:
                for name,row in answers.items():
                    plan = PI.confirmed_parse(PI.parse_shorthand(str(name)), info, row)
                    if plan is not None:
                        x = _f32(plan.normalized)
                        if x != plan.normalized:
                            rounded[name] = x
            if rounded:
                from .param_display import _formats
                labels = dict(_formats(self, project, plugin_id, pid, list(dict.fromkeys(rounded.values()))))
                for name,x in rounded.items():
                    answers[name] = dict(answers[name], normalized=x, display_of_parsed=labels.get(x))
                    # The ordinary forward search handles changed or missing labels.
            combined.update(answers)
        return reply, combined

    def call(self, wire):
        op, _, rest = wire.partition(":")
        if op != values.OP:
            raise ValueError("Expected a read-only parameter formatter.")
        if getattr(self.binding, "direct_id", False) and self.binding.slot == "instrument":
            from .host16_instrument_lane import _forms
            # Use the same display-only controller access as the lane read, not a parameter change.
            form = _forms(self.session, True)[1] or ""
            if form == "lane" and rest.endswith(f":ids={self.binding.parameter_id}:steps=1"):
                # The ordinary instrument lane accepts explicit ID and read-only format only.
                # The same shared resolver fills missing labels through its native format pass.
                rest = rest.removesuffix(":steps=1")
            reply = values.read(self.session, rest, instrument=form)
        else:
            reply = values.read(self.session, rest)
        check_read(reply)
        self.binding.check(reply)
        params = reply["parameters"]
        if (len(params) != 1 or params[0].get("known") is not True
                or params[0].get("id") != self.binding.parameter_id
                or type(params[0].get("step_count")) is not int or params[0]["step_count"] < 0
                or reply.get("metadata_rows_scanned") != reply.get("parameter_count")):
            raise BridgeError("The plug-in did not return one complete parameter for this lane.",
                              request_id=reply.get("id"), outcome="not_submitted")
        row = params[0]
        if any(k in row and not isinstance(row[k], str) for k in ("title", "units")):
            raise ValueError("The plug-in returned invalid parameter name or units.")
        metadata = tuple(row.get(k) for k in ("index", "step_count", "title", "units", "unit_id", "flags"))
        if self.metadata is not None and metadata != self.metadata:
            raise BridgeError("The plug-in parameter definition changed while resolving display values.",
                              request_id=reply.get("id"), outcome="not_submitted")
        self.metadata = metadata
        self.step_count = row["step_count"]
        return reply


def _values(session, binding, plugin_id, names, evidence=None):
    # The old unscoped parameter pages can read values but cannot format arbitrary
    # targets. Never parse the displayed number as normalized, or try a setter.
    from ..facade import CubaseStudio
    prefix = f"Plug-in {plugin_id}, automation parameter {binding.parameter_id}"
    if not values.enabled(session.only) or (str(binding.slot).startswith("strip")
                                            and not getattr(binding, "direct_id", False)):
        raise ValueError(f"{prefix}: this bridge cannot verify option names or display values for this "
                         "slot. Use normalized (0..1) instead. Nothing was written.")
    previous = session.turn.plugin_id
    try:
        session.turn.plugin_id = plugin_id
        source = _OptionSource(session, binding)
        mapped = CubaseStudio._option_values(source, session.project, plugin_id, binding.parameter_id,
                                              list(dict.fromkeys(names)))
        if evidence is not None:
            evidence.extend(source.option_labels)
        return mapped, source.step_count
    except ValueError as exc:
        raise ValueError(f"{prefix}: {exc} Use normalized (0..1) for a direct value.") from exc
    except BridgeError as exc:
        raise BridgeError(f"{prefix}: cannot confirm the display mapping. {exc} "
                          "Nothing was written. Refresh the instance or use normalized (0..1).",
                          request_id=getattr(exc, "request_id", None), outcome="not_submitted") from exc
    finally:
        session.turn.plugin_id = previous


def prepare(session, binding, plugin_id, action, kw, options, evidence=None):
    """Resolve every text value on the bound instance before any lane creation or write."""
    from ..facade import AgentAutomationPointInput
    steps = None
    if action == "add_points" and kw.get("points"):
        points = [p if isinstance(p, AgentAutomationPointInput) else AgentAutomationPointInput.model_validate(p)
                  for p in kw["points"]]
        names = [p.option for p in points if p.option is not None]
        if any((p.normalized is None and p.option is None) or p.db is not None or p.linear_gain is not None
               for p in points):
            raise ValueError("Plug-in automation points require normalized (0..1) or option "
                             "(an exact option name or displayed value such as '1.4 s').")
        if names:
            mapped, steps = _values(session, binding, plugin_id, names, evidence)
            options.update(mapped)
            # D156 add_points explicitly prefers the option if both were given.
            points = [p.model_copy(update={"option": None, "normalized": mapped[p.option]})
                      if p.option is not None else p for p in points]
        kw["points"] = points
    elif action == "edit_points" and kw.get("edits"):
        # Validate conflicting IDs and mutually exclusive option/normalized according
        # to the plug-in branch before converting the entries to channel-lane scalars.
        items = [p if isinstance(p, AutomationValueEdit) else AutomationValueEdit.model_validate(p)
                 for p in kw["edits"]]
        structural = any(p.structural for p in items)
        if structural and len({p.point_id for p in items}) != len(items):
            raise ValueError("Combine all changes for each point_id in one edit row.")
        scalars = [p for p in items if not p.structural or any(v is not None for v in
                   (p.option, p.normalized, p.linear_gain, p.db))]
        requested = value_edits(scalars, "plugin_parameter", None, None) if scalars else {}
        names = [v for v in requested.values() if isinstance(v, str)]
        if names:
            mapped, steps = _values(session, binding, plugin_id, names, evidence)
            options.update(mapped)
            if structural:
                items = [p.model_copy(update={"option": None, "normalized": mapped[p.option]})
                         if p.option is not None else p for p in items]
            else:
                kw["edits"] = [AutomationValueEdit(point_id=pid, normalized=mapped[v] if isinstance(v, str) else v)
                               for pid, v in requested.items()]
        if structural:
            kw["edits"] = items
    if options and steps is not None:
        return replace(binding, display_targets=tuple((k, v, steps) for k, v in options.items()))
    return binding


def _f32(x):
    return unpack("=f", pack("=f", x))[0]


def _encoded(value, steps):
    """The 16 wire takes the requested SDK value. Cubase stores and decodes binary32."""
    if not steps:
        raw = _f32(value)
        return raw, raw
    from .automation import plugin_step
    index = plugin_step(value, steps)
    raw = _f32(_f32(index / steps) * steps)
    return raw, _f32(raw / steps)


def option_labels(evidence, steps):
    """Key the pre-write formatter result by *both* readback floats.
    Snapping to a different played coordinate or ambiguous labels loses only
    the annotation, never a verified write. No gesture-to-gesture reuse."""
    labels = {}
    for value, text, source in evidence:
        raw, played = _encoded(value, steps)
        if _f32(value) != played:
            continue
        key = raw, played
        if labels.setdefault(key, (text, source)) != (text, source):
            labels[key] = None
    return labels


def observed_label(labels, point, normalized, steps):
    raw = point.get("native_float_value")
    if (type(raw) in (float, int) and 0 <= raw <= (steps or 1)
            and "stored_value_out_of_range" not in point):
        return labels.get((_f32(raw), _f32(normalized)))


def value_matches(asked, point, steps):
    """Only a value written by this edit. Never reject untouched legacy values above unity."""
    native = point.get("native_float_value")
    if not (type(native) in (int, float) and 0 <= native <= (steps or 1) and 0 <= asked <= 1):
        return False
    raw, played = _encoded(asked, steps)
    # emitRows and emitValue each print %.9g; compare the floats those strings represent.
    if _f32(native) != raw:
        return False
    if "normalized" not in point and not steps:
        return True  # Older continuous replies can supply the stored value alone.
    seen = point.get("normalized")
    return type(seen) in (int, float) and 0 <= seen <= 1 and _f32(seen) == played


def check_steps(binding, reply):
    """A native step may snap a normalized request. An explicit option must still be that option."""
    from .automation import plugin_step
    from .host16_automation_rows import _steps
    steps = _steps(reply)
    if not steps:
        return
    for text, value, sdk_steps in binding.display_targets:
        _, played = _encoded(value, steps)
        if sdk_steps:
            fits = plugin_step(played, sdk_steps) == plugin_step(value, sdk_steps)
        else:
            fits = played == _f32(value)
        if not fits:
            raise BridgeError(f"Cannot confirm {text!r} for plug-in automation parameter {binding.parameter_id}. "
                              f"The lane snaps {value:g} to {played:g}. Use normalized to request native snapping.",
                              request_id=reply.get("id"), outcome="not_submitted")


def receipt(out, plugin_id, binding, options):
    """Expose the real parameter on each public sub-operation. Leave native evidence intact."""
    from ..facade import automation_value_convention
    if not isinstance(out, dict):
        return out
    convention = automation_value_convention("plugin_parameter", None)

    def visit(item, *, root=False):
        if isinstance(item, list):
            for value in item:
                visit(value)
        elif isinstance(item, dict):
            if root or item.get("parameter_key") == "pan":
                if item.get("parameter_key") == "pan":
                    item.pop("parameter_key")
                item.update(plugin_id=plugin_id, parameter_id=binding.parameter_id)
                track_id = f"{binding.project_id}.{binding.track}"
                if item.get("channel_id") == track_id or (
                        item.get("track_id") == track_id and item.get("channel_id_kind") == "mixer"):
                    from .host16_reads import automation_ids
                    item.update(automation_ids(track_id, f"{binding.project_id}.{binding.native}"))
                if root or "value_convention" in item:
                    item["value_convention"] = convention
                if item.get("value_unit") == "pan_normalized":
                    item["value_unit"] = "SDK_normalized"
            for k, value in item.items():
                if k not in ("native_reply", "native_receipt", "raw", "points", "added_points"):
                    visit(value)

    visit(out, root=True)
    if options:
        out["resolved_options"] = options
    return out
