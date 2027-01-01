"""Vital's public preset JSON. Keep unsupported waveform editors and tuning intact."""

import json, math, re
from . import synth_vital_actions as actions, synth_vital_tables as tables
from . import synth_vital_motion as motion, synth_envelopes
from .synth_codec import sha


# Vital's nine fixed slots. The scalar is the mixed-radix rank of
# the prefix inversions. See upstream synth_constants.h & framework/utils.cpp.
EFFECTS = (
    "chorus",
    "compressor",
    "delay",
    "distortion",
    "eq",
    "filter_fx",
    "flanger",
    "phaser",
    "reverb",
)


def chain(value):
    if (
        type(value) not in (int, float)
        or not math.isfinite(value)
        or int(value) != value
        or not 0 <= value < math.factorial(len(EFFECTS))
    ):
        raise ValueError("Unrecognized effect_chain_order, preserved without changing the rack")
    remaining = list(EFFECTS)
    n = int(value)
    reversed_names = []
    while remaining:
        n, d = divmod(n, len(remaining))
        reversed_names.append(remaining.pop(-d - 1))
    return reversed_names[::-1]


def chain_code(names):
    if len(names) != len(EFFECTS) or set(names) != set(EFFECTS):
        raise ValueError("Order must contain all nine existing Vital slot names once")
    active = []
    code = 0
    for name in names:
        at = EFFECTS.index(name)
        code = code * (len(active) + 1) + sum(prev > at for prev in active)
        active.append(at)
    return code


def step_name(s):
    return actions.step(s)


def review(o):
    s = o["settings"]
    links = {}
    targets = {}
    tables = []
    for slot, r in enumerate(s["modulations"], 1):
        if r.get("source"):
            pre = f"modulation_{slot}_"
            links[str(slot)] = dict(r, params={k[len(pre) :]: v for k, v in s.items() if k.startswith(pre)})
            targets.setdefault(r["destination"], []).append(slot)
    for t in s["wavetables"]:
        tables.append(
            dict(
                name=t.get("name"),
                **{k: t[k] for k in ("full_normalize", "remove_all_dc") if k in t},
                components=[
                    dict(
                        type=c["type"],
                        group=idx,
                        keyframes=len(c.get("keyframes", ())),
                        positions=[r.get("position") for r in c.get("keyframes", ())],
                    )
                    for idx, g in enumerate(t["groups"], 1)
                    for c in g["components"]
                ],
                hash=sha(json.dumps(t["groups"], sort_keys=True, separators=(",", ":")).encode()),
            )
        )
    fx = {}
    for name in (
        "chorus",
        "compressor",
        "delay",
        "distortion",
        "eq",
        "filter_fx",
        "flanger",
        "phaser",
        "reverb",
    ):
        p = {k: v for k, v in s.items() if k.startswith(name + "_")}
        if p:
            fx[name] = p
    code = s.get("effect_chain_order")
    try:
        order = chain(code)
    except (ValueError, TypeError, OverflowError):
        order = None
    rack = [
        dict(
            ref=name,
            index=i,
            type=name,
            bypass=not bool(s.get(name + "_on", 0)),
            mix=s.get(name + "_dry_wet", s.get(name + "_mix")),
        )
        for i, name in enumerate(order or ())
    ]
    return dict(
        **motion.motion_review(s),
        fx_order=order,
        fx_timing=actions.clock_info(s),
        fx_rack=rack,
        active_fx=[row["ref"] for row in rack if not row["bypass"]],
        version=o.get("synth_version"),
        macros={k: v for k, v in o.items() if k.startswith("macro")},
        wavetables=tables,
        modulations=links,
        modulators_by_target=targets,
        fx=fx,
        effect_chain_order=s.get("effect_chain_order"),
        params={
            k: v
            for k, v in s.items()
            if not isinstance(v, (dict, list, str)) and not k.startswith("modulation_")
        },
    )


def setvalue(s, k, v):
    if k not in s or not isinstance(s[k], (int, float)):
        raise ValueError("Unknown scalar " + k)
    if (
        isinstance(v, str)
        and v.strip().lower().endswith("s")
        and re.fullmatch(r"env_\d+_(attack|decay|delay|hold|release)", k)
    ):
        v = v.strip().lower()
        v = math.pow(float(v[:-2]) * 0.001 if v.endswith("ms") else float(v[:-1]), 0.25)
    if not math.isfinite(float(v)):
        raise ValueError("Non-finite " + k)
    s[k] = float(v)


def _vital_prefix(target) -> str:
    if not isinstance(target, str) or not target.strip():
        return ""
    norm = re.sub(r"[^a-z0-9]+", "_", target.strip().lower()).strip("_")
    norm = re.sub(r"([a-z])(\d)", r"\1_\2", norm)
    aliases = {
        "envelope_1": "env_1", "envelope_2": "env_2", "envelope_3": "env_3",
        "envelope_4": "env_4", "envelope_5": "env_5", "envelope_6": "env_6",
        "oscillator_1": "osc_1", "oscillator_2": "osc_2", "oscillator_3": "osc_3",
        "osc_a": "osc_1", "osc_b": "osc_2", "osc_c": "osc_3",
        "filter_fx": "filter_fx", "fx_filter": "filter_fx",
        "eq": "eq", "equalizer": "eq",
    }
    norm = aliases.get(norm, norm)
    return norm + "_" if norm else ""


def _is_vital_scalar(s: dict, key: str) -> bool:
    val = s.get(key)
    return key in s and isinstance(val, (int, float)) and not isinstance(val, bool)


def _resolve_vital_key(s: dict, raw_key: str, prefix: str = "") -> str:
    norm = re.sub(r"[^a-z0-9]+", "_", str(raw_key).strip().lower()).strip("_")
    if prefix:
        cand = prefix + norm
        if _is_vital_scalar(s, cand):
            return cand
        # Handle shorthand like target="ENV 1", param="env_release" -> "env_1_release"
        base = prefix.split("_", 1)[0] + "_"
        if norm.startswith(base) and _is_vital_scalar(s, prefix + norm[len(base):]):
            return prefix + norm[len(base):]
        # Accept already-prefixed exact/normalized key (e.g. target="ENV 1", param="env_1_attack")
        if raw_key.startswith(prefix) and _is_vital_scalar(s, raw_key):
            return raw_key
        if norm.startswith(prefix) and _is_vital_scalar(s, norm):
            return norm
        # Fail closed with prefixed key so mismatched targets never silently hit top-level scalars
        return cand if not raw_key.startswith(prefix) else raw_key
    if _is_vital_scalar(s, raw_key):
        return raw_key
    if _is_vital_scalar(s, norm):
        return norm
    return raw_key


def edit(o, edits, *, protected=()):
    s = o["settings"]
    notes = []
    range_warnings = []
    for j, e in enumerate(edits):
        try:
            op = e["op"]
            p = dict(e.get("params", {}))
            if op == "wave":
                i = motion.source(e) - 1
                tag = f"osc_{i + 1}_"
                p = motion.voice(e, tag, {k if k in s else tag + k: v for k, v in p.items()})
                notes.append(dict(edit=j, **tables.assign(s, i, e)))
            elif op == "lfo":
                p = motion.lfo(s, e)
            elif op == "osc":
                tag = f"osc_{motion.source(e)}_"
                p = motion.voice(e, tag, {_resolve_vital_key(s, k, tag): v for k, v in p.items()})
            elif op == "sample":
                if "path" in e:
                    notes.append(motion.sample(s, e))
                p = motion.voice(e, "sample_", {_resolve_vital_key(s, k, "sample_"): v for k, v in p.items()})
            elif op == "env":
                num = e.get("number")
                if num is None and isinstance(e.get("target"), str):
                    m = re.search(r"(\d+)", e["target"])
                    if m:
                        num = int(m.group(1))
                tag = f"env_{1 if num is None else num}_"
                props = {str(k).strip().lower(): v for k, v in p.items()}
                props.update(
                    {
                        key: e[key]
                        for key in (
                            "delay",
                            "attack",
                            "hold",
                            "decay",
                            "sustain",
                            "release",
                            "attack_power",
                            "decay_power",
                            "release_power",
                        )
                        if key in e
                    }
                )
                if not props:
                    raise ValueError("Provide at least one envelope parameter")
                p = {_resolve_vital_key(s, k, tag): v for k, v in props.items()}
            elif op == "mod":
                notes.extend(actions.routes(s, e, j, setvalue, protected))
                continue
            elif op == "fx":
                p, receipt = actions.effect(s, e, j, p, EFFECTS, chain, chain_code)
                if receipt:
                    notes.append(receipt)
            elif op == "fx_order":
                names = [step_name(q) for q in e["order"]]
                if len(names) != len(EFFECTS):
                    names = actions.reorder(chain(s["effect_chain_order"]), names)
                s["effect_chain_order"] = float(chain_code(names))
                notes.append(dict(edit=j, order=names))
            elif op == "macro":
                k = "macro" + str(e["number"])
                if k not in o:
                    raise ValueError("Unknown macro")
                if "name" in e:
                    if not isinstance(e["name"], str):
                        raise ValueError("Use a text macro name")
                    o[k] = e["name"]
                if "value" in e:
                    p[f"macro_control_{e['number']}"] = e["value"]
            elif op == "set":
                prefix = _vital_prefix(e.get("target"))
                p = {_resolve_vital_key(s, k, prefix): v for k, v in p.items()}
            else:
                raise ValueError("Use wave, osc, sample, env, lfo, mod, macro, fx, fx_order or set")
            for k, v in p.items():
                setvalue(s, k, v)
                if o.get("synth_version") == "1.5.5":
                    synth_envelopes.vital(range_warnings, j, k, s[k])
        except Exception as err:
            raise ValueError(f"edit[{j}]: {err or type(err).__name__}") from err
    return dict(notes=notes, **({"range_warnings": range_warnings} if range_warnings else {}))
