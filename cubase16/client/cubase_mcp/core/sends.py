"""Send slot numbers, checked against the host this session is bound to (R1-C1).

D156 capped sends at 1..8 in eleven client places. That was Cubase 15's own count, so on Cubase 16 (16 sends per
Steinberg's documentation) it became a client limit tighter than the host (paradigm 2.1). The count now comes from
the host: a count the bridge reported for the channel wins, else core/host_caps for the bound build. A send above it
is answered with the host-true reason and a usable alternative; an unknown build is not checked here at all (the
bridge / Cubase answers).
"""
from __future__ import annotations

from . import host_caps

# Max over every known host: the schema bound (core/host_caps KNOWN). Runtime checks use the bound host's value.
SCHEMA_MAX = max(c.sends.value or 0 for c in host_caps.KNOWN.values())


def send_limit(reported: int | None = None) -> host_caps.Limit:
    caps = host_caps.active()
    if type(reported) is int and reported > 0:
        return host_caps.Limit(reported, "host-reported", "verified on host")
    return caps.sends


def beyond_host_text(number: int, limit: host_caps.Limit, caps: host_caps.HostCaps | None = None) -> str:
    caps = caps or host_caps.active()
    text = (f"send_number={number}: this channel has {limit.value} sends on {caps.label} "
            f"({limit.source}, {limit.state}).")
    if caps.major is not None and caps.major < 16 and number <= max(SCHEMA_MAX, 16):
        text += " Sends 9-16 exist from Cubase 16 on."
    text += (f" Use a free send 1-{limit.value} instead (routing_read(target=<channel>, route='send', send_number=N) shows "
             f"each send's destination), or route the tracks to a Group channel and send from the Group.")
    return text


def check_send_number(number: object, *, reported: int | None = None, error: type[Exception] = ValueError) -> int:
    """1-based MixConsole send number. Raises `error` with the host-true reason; returns the number."""
    if type(number) is not int or number < 1:
        raise error("Use the visible send number (send_number=1, 2, ...), as in MixConsole.")
    limit = send_limit(reported)
    if limit.value is not None and number > limit.value:
        raise error(beyond_host_text(number, limit))
    return number


def check_send_slot(slot: object, *, error: type[Exception] = ValueError) -> int:
    """0-based native send slot (send_pre / send_pan fields)."""
    if type(slot) is not int or slot < 0:
        raise error("send_slot must be a 0-based send slot (send 1 = slot 0).")
    check_send_number(slot + 1, error=error)
    return slot


def level_key(number: int) -> str:
    """Native channel-automation key of a 1-based send (send 1 -> send0_level)."""
    return f"send{number - 1}_level"


def number_of_key(key: object) -> int | None:
    import re
    match = re.fullmatch(r"send(\d{1,2})_level", key) if isinstance(key, str) else None
    return int(match[1]) + 1 if match and str(int(match[1])) == match[1] else None
