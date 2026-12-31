"""Capability matrix keyed by the verified host version (R1-C1).

One record per host build this client knows. Cubase 15.0.30.287 keeps exactly the constants the client used before
(moved here unchanged from core/automation.py, core/editor_selection.py, adapters/track_ops.py and
core/track_delete.py). Cubase 16.0.5.174 is identified, but every host-binary table is unknown until it is measured
on that build: a feature that needs one answers `unmapped(...)` ("unknown on Cubase 16.0.5.174: <what> not yet
mapped") instead of guessing. Any other version is `unknown` with its real version string; it is never treated as
15 or 16.

Every limit names its source and verification state:
  source: "host-reported" (the bridge/Cubase answered it), "Steinberg docs", "our code" (a client constant)
  state:  "verified on host" (seen on a live host of that build), "documented, unverified on host",
          "unverified on host", "unknown"

`active()` is the record of the host this session is bound to (core/host_identity.HostPin sets it). With no
identity at all (legacy bridge, offline tests) it is the 15.0.30.287 record, exactly as before.
"""
from __future__ import annotations

from collections.abc import Callable, Iterator
from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import dataclass, field, replace
from threading import Lock


@dataclass(frozen=True)
class Limit:
    value: int | None
    source: str
    state: str

    def as_dict(self) -> dict:
        return {"value": self.value, "source": self.source, "state": self.state}


@dataclass(frozen=True)
class HostCaps:
    profile: str | None          # bridge profile id, e.g. "c15_0_30_287"
    version: str | None          # file version of the host image
    known: bool
    exe_name: str | None
    program_dir: str | None      # folder under Program Files\Steinberg
    prefs_dir: str | None        # folder under %APPDATA%\Steinberg
    sends: Limit
    inserts: Limit
    strip_modules: Limit
    instrument_stack_layers: Limit
    # Host-binary tables (RVAs into the host image). None = not mapped for this build.
    curve_shapes: dict | None = None
    editor_classes: dict | None = None
    project_window_vt: str | None = None
    track_kind_rvas: dict | None = None
    instrument_stack_rvas: dict | None = None
    dialog_rules_verified: bool = False
    hub_titles: tuple[str, ...] = ("Cubase Pro Hub", "Cubase Hub")
    verification: str = "offline only"
    reason: str | None = None
    notes: tuple[str, ...] = field(default_factory=tuple)

    @property
    def major(self) -> int | None:
        try:
            return int(str(self.version).split(".")[0])
        except (TypeError, ValueError):
            return None

    @property
    def label(self) -> str:
        return f"Cubase {self.version}" if self.version else "Cubase (version unknown)"

    def unmapped(self, what: str) -> str:
        """The precise answer for a feature whose host table is not measured on this build."""
        return f"unknown on {self.label}: {what} not yet mapped"

    def summary(self) -> dict:
        """Short, model-facing: what this host has and what is not yet mapped."""
        missing = [name for name, table in (("curve shape classes", self.curve_shapes),
                                            ("editor selection classes", self.editor_classes),
                                            ("project window class", self.project_window_vt),
                                            ("track kind classes", self.track_kind_rvas)) if not table]
        out = {"profile": self.profile, "known": self.known, "verification": self.verification,
               "send_slots": self.sends.as_dict()}
        if missing:
            out["not_yet_mapped"] = missing
        if self.reason:
            out["reason"] = self.reason
        return out


# --- Cubase 15.0.30.287: the constants D156 shipped, unchanged -------------------------------------------------
C15 = HostCaps(
    profile="c15_0_30_287", version="15.0.30.287", known=True,
    exe_name="Cubase15.exe", program_dir="Cubase 15", prefs_dir="Cubase 15_64",
    # 8 sends: host-reported by the mixer read on 15 (reported_slot_count) and Steinberg's 15 manual.
    sends=Limit(8, "host-reported", "verified on host"),
    inserts=Limit(16, "our code", "verified on host"),
    strip_modules=Limit(6, "our code", "verified on host"),
    instrument_stack_layers=Limit(None, "Steinberg docs", "feature absent before Cubase 16"),
    # core/automation.py observed_channel_shapes: owner vtables (kind 1 / kind 2) and interpolators.
    curve_shapes={"owner_kind1": 0x61CFDC0, "owner_kind2": 0x5F91908, "linear": 0x6668380, "step": 0x66683C0},
    # core/editor_selection.py
    editor_classes={"piano_view": "5f192b0", "part_context": "61d4d78"},
    # adapters/track_ops.py resolve_project_hwnd
    project_window_vt="0x60f6150",
    # core/track_delete.py (live probe p2 on 15.0.6.139; used unchanged on 15.0.30 since D1xx)
    track_kind_rvas={"61e3fd8": "channel", "60a2bb0": "marker", "6059268": "chord", "61dd068": "tempo",
                     "61db138": "signature", "6145b20": "sampler", "62cdcf8": "ruler"},
    dialog_rules_verified=True,
    verification="verified live (D156 deploys)",
)

# --- Cubase 16.0.5.174: identified; nothing host-binary measured yet -------------------------------------------
C16 = HostCaps(
    profile="c16_0_5_174", version="16.0.5.174", known=True,
    exe_name="Cubase 16.exe", program_dir="Cubase 16", prefs_dir="Cubase 16_64",
    # Observed on an audio channel in 16.0.5.174. Use live per-channel counts where available.
    sends=Limit(16, "host-reported", "verified on host"),
    inserts=Limit(16, "our code", "unverified on host"),
    strip_modules=Limit(6, "our code", "unverified on host"),
    instrument_stack_layers=Limit(8, "Steinberg docs", "documented, unverified on host"),
    # The table the 16 bridge itself matches (native host16_automation_profile.hpp: owner_kind1 .. step).
    curve_shapes={"owner_kind1": 0x44694D0, "owner_kind2": 0x41D5750, "linear": 0x47AB080, "step": 0x47AB0C8},
    dialog_rules_verified=False,
    verification="Static client profile. In cubase_status see connected and host for this session, capabilities for build support.",
    notes=("host-binary tables (editor classes, project window, track kinds, instrument stack) "
           "not measured on 16.0.5.174",),
)

KNOWN: dict[str, HostCaps] = {C15.version: C15, C16.version: C16}


def profile_id(version: str | None) -> str | None:
    if not version:
        return None
    return "c" + version.replace(".", "_")


def unknown(version: str | None, exe_name: str | None = None, reason: str | None = None) -> HostCaps:
    """A host this client has no record for: report its real version; no limits or tables are assumed."""
    return HostCaps(
        profile=profile_id(version), version=version, known=False, exe_name=exe_name,
        program_dir=None, prefs_dir=None,
        sends=Limit(None, "unknown", "unknown"), inserts=Limit(None, "unknown", "unknown"),
        strip_modules=Limit(None, "unknown", "unknown"), instrument_stack_layers=Limit(None, "unknown", "unknown"),
        dialog_rules_verified=False, verification="unknown build",
        reason=reason or f"Cubase {version or '(no version)'} is not a build this client knows "
                         f"(known: {', '.join(KNOWN)}).",
    )


def for_version(version: str | None, exe_name: str | None = None) -> HostCaps:
    """Exact-version lookup. None (no identity reported, e.g. a legacy bridge) is the 15.0.30.287 record."""
    if version is None:
        return C15
    caps = KNOWN.get(version)
    return caps if caps is not None else unknown(version, exe_name)


# --- the session's bound host --------------------------------------------------------------------------------
# R10-C3 (CODEX P1-1): the record belongs to the session, not to the process. A call runs inside its session's scope
# (NativeMailbox.session() and the MCP dispatcher set it), so two sessions in one process never read each other's
# host. The process-wide value stays only as the fallback outside any session scope (one stdio session per process:
# the same value as before).
_ACTIVE: list[HostCaps] = [C15]
_LOCK = Lock()
_SESSION_CAPS: ContextVar[Callable[[], "HostCaps | None"] | None] = ContextVar("cubase_session_caps", default=None)


def active() -> HostCaps:
    source = _SESSION_CAPS.get()
    if source is not None:
        caps = source()
        if caps is not None:
            return caps
    return _ACTIVE[0]


def set_active(caps: HostCaps | None) -> None:
    with _LOCK:
        _ACTIVE[0] = caps if caps is not None else C15


@contextmanager
def session_scope(source: Callable[[], "HostCaps | None"] | None) -> Iterator[None]:
    """Inside this scope active() is the record of `source` (a session's pin), evaluated at each use, so a pin that
    learns a richer identity of the same process is seen at once."""
    token = _SESSION_CAPS.set(source)
    try:
        yield
    finally:
        _SESSION_CAPS.reset(token)


def with_reported_sends(caps: HostCaps, count: int | None) -> HostCaps:
    """The host's own answer wins over the matrix (paradigm 2.1)."""
    if type(count) is not int or count <= 0:
        return caps
    return replace(caps, sends=Limit(count, "host-reported", "verified on host"))


# --- shared answer shapes ------------------------------------------------------------------------------------
def unavailable(caps: HostCaps, what: str, alternatives: list[str] | None = None) -> dict:
    out = {"status": "unavailable_on_host", "host": caps.label, "reason": caps.unmapped(what)}
    if alternatives:
        out["alternatives"] = alternatives
    return out


def not_available(reply: object) -> bool:
    """The bridge refused an op it has not enabled on this build, before any write (R1-N1 1.3)."""
    return (isinstance(reply, dict) and reply.get("ok") is not True and reply.get("error") == "not_available_on_build"
            and reply.get("write_attempted") is not True)


def not_available_text(reply: dict) -> str:
    """Wording for the bridge's `not_available_on_build` refusal (native contract R1-A §5.2). Tolerant parse."""
    op = reply.get("operation") or reply.get("op") or "this operation"
    host = reply.get("host") if isinstance(reply.get("host"), dict) else {}
    version = reply.get("host_version") or host.get("version") or "this host"
    verified = reply.get("verified_on")
    reason = reply.get("reason")
    parts = [f"Cubase {version}: the loaded bridge has not enabled {op} on this host build"]
    if isinstance(verified, list) and verified:
        parts[0] += f" (verified on {', '.join(map(str, verified))})"
    text = parts[0] + "."
    if isinstance(reason, str) and reason:
        text += f" {reason.rstrip('.')}."
    text += (" Nothing was written. Tools that do not need it keep working; cubase_status lists what works on this "
             "host. Use Cubase directly for this step.")
    return text
