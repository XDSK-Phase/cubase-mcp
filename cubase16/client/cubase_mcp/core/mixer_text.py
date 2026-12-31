"""Input spellings on 15's existing public controls. No native text setter or formatted readback."""
from __future__ import annotations

import math
import re

# The public scale is a fraction, the distance
# from centre in a labelled position is a 0..100 side amount, never a gain.
PRE_FIELDS = frozenset(("pre_gain", "phase_invert", "pre_low_cut", "pre_high_cut", "pre_low_cut_on", "pre_high_cut_on"))


def pan_input(value):
    """Bind pan aliases before comparing pan and pan_normalized. Numeric strings stay numeric."""
    if value is None:
        return None
    if isinstance(value, str):
        text = value.strip().casefold()
        from .param_intent import _pan_quantity
        if text in {"中", "居中", "中央"}:
            text = "c"
        for prefix, side in (("left","l"), ("right","r"), ("左","l"), ("右","r")):
            if text.startswith(prefix):
                text = side + text[len(prefix):]
                break
        if text in ("l", "r"):
            text += "100"
        signed = _pan_quantity(text)
        if signed is not None and -100 <= signed.value <= 100:
            return (100 + signed.value) / 200
        try:
            value = float(text)
        except ValueError:
            pass
    if type(value) in (int, float) and 0 <= value <= 1 and math.isfinite(value):
        return float(value)
    raise ValueError("Use pan 0..1 or a side and distance from centre (L30, C, R50, 左 30, 右 50, at most 100).")


def send_position(value):
    if not isinstance(value, str):
        return value
    text = value.strip().casefold()
    if switch := re.fullmatch(r"(pre|post)(?:[\s_-]?fader)?", text):
        return switch[1] == "pre"
    if text in {"推子前", "true", "on", "yes", "1", "t", "y"}:
        return True
    if text in {"推子后", "false", "off", "no", "0", "f", "n"}:
        return False
    raise ValueError("Use pre_fader=true (Pre, 推子前) or false (Post, 推子后).")
