"""Which Cubase this MCP session talks to (R1-C1).

* `enumerate_hosts()` lists running Cubase images (`Cubase15.exe`, `Cubase 16.exe`, any `Cubase<N>.exe`) from a
  Toolhelp snapshot, with image path and file version read from disk. Nothing is sent to a host, no window is
  touched. Tests replace the source with `set_process_source`.
* `HostDescriptor` is one host: product, version, exe, pid, bridge build, mailbox, profile, known | unknown+reason.
  `from_status()` builds it from the bridge's `status` reply (new bridges report a `host` block, R1-A §5.1) and
  reconciles it with the process image; an old bridge reports nothing, which means "legacy bridge, Cubase 15 only"
  (the legacy DLL refuses to start in any other host image), exactly as before.
* `HostPin` (one per NativeMailbox, i.e. per server session) binds the session to one host identity
  (pid + version + project). A reply from another host is a named protection, `host_pin_mismatch`, never silently
  adopted. The only re-bind without cubase_status is the case the client always handled: the pinned process is
  gone and the same Cubase build answers (the user restarted Cubase) - and not even that inside the automatic
  stale-read retry (`no_adopt()`), inside a batch, or for a write.
* R1-C2 `read_discovery()`: the identity service writes its `status` document to `<mailbox>/bridge-host.json` at start
  and deletes it at stop (R1-N1 1.3). It is read tolerantly as an extra discovery source (which unknown-build mailbox
  is live, what to tell the user when no bridge answers) and is never trusted over a live `status` reply: a file
  whose pid is not running is reported as stale, and a file that disagrees with the live reply is reported, not used.
"""
from __future__ import annotations

from collections.abc import Callable, Iterator
from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import asdict, dataclass, field, replace
from itertools import count
import json
import os
from pathlib import Path
import re
import sys
from threading import Lock
import weakref

from . import host_caps, host_edition
from .mailbox import BridgeError

IMAGE = re.compile(r"^cubase(?: ?(\d+))?\.exe$", re.IGNORECASE)
PIN_CODE = "host_pin_mismatch"


@dataclass(frozen=True)
class RunningHost:
    pid: int
    exe_name: str
    exe_path: str | None = None
    file_version: str | None = None


@dataclass(frozen=True)
class HostDescriptor:
    product: str
    version: str | None
    exe_name: str | None
    pid: int | None
    profile: str | None
    known: bool
    reason: str | None = None
    exe_path: str | None = None
    exe_sha256_prefix: str | None = None
    bridge_build_id: str | None = None
    bridge_variant: str | None = None
    mailbox: str | None = None
    source: str = "process_image"     # bridge_status | process_image | legacy_bridge
    availability: dict | None = None
    send_slot_bound: int | None = None  # R1-N1 status `send_slot_bound`: the bridge's send parser bound
    bridge_mode: str | None = None      # R1-N1: "identity_service" on non-Full profiles

    @property
    def label(self) -> str:
        v = f"Cubase {self.version}" if self.version else "Cubase (version unknown)"
        return f"{v} (pid {self.pid})" if self.pid else v

    @property
    def caps(self) -> host_caps.HostCaps:
        if self.version is None and not self.known:
            return host_caps.unknown(None, self.exe_name, self.reason)
        caps = host_caps.for_version(self.version, self.exe_name)
        if not self.known and caps.known:
            return host_caps.unknown(self.version, self.exe_name, self.reason)
        if self.known and type(self.send_slot_bound) is int and self.send_slot_bound > 0                 and self.send_slot_bound != caps.sends.value:
            # The bridge's own bound for this build differs from our matrix: the bridge answers, not our table.
            caps = replace(caps, sends=host_caps.Limit(self.send_slot_bound, "bridge send_slot_bound",
                                                                 caps.sends.state))
        return caps

    def brief(self) -> dict:
        out = {"product": self.product, "version": self.version, "exe": self.exe_name, "pid": self.pid,
               "profile": self.profile, "known": self.known}
        if self.reason:
            out["reason"] = self.reason
        if self.bridge_build_id:
            out["bridge_build"] = self.bridge_build_id
        if self.mailbox:
            out["mailbox"] = self.mailbox
        if self.bridge_mode:
            out["bridge_mode"] = self.bridge_mode
        out["identity_source"] = self.source
        return out

    def as_dict(self) -> dict:
        return {k: v for k, v in asdict(self).items() if v is not None}


# --- process / file-version sources (replaceable for offline tests) ------------------------------------------
def _win_hosts() -> list[RunningHost]:
    if sys.platform != "win32":
        return []
    import ctypes
    from ctypes import wintypes

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [("dwSize", wintypes.DWORD), ("cntUsage", wintypes.DWORD), ("th32ProcessID", wintypes.DWORD),
                    ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wintypes.DWORD),
                    ("cntThreads", wintypes.DWORD), ("th32ParentProcessID", wintypes.DWORD),
                    ("pcPriClassBase", wintypes.LONG), ("dwFlags", wintypes.DWORD),
                    ("szExeFile", wintypes.WCHAR * 260)]

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    k32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    k32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    k32.CloseHandle.argtypes = [wintypes.HANDLE]
    k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    k32.OpenProcess.restype = wintypes.HANDLE
    k32.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR,
                                               ctypes.POINTER(wintypes.DWORD)]
    snap = k32.CreateToolhelp32Snapshot(0x2, 0)
    if not snap or snap == ctypes.c_void_p(-1).value:
        return []
    found: list[tuple[int, str]] = []
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        ok = k32.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            if entry.th32ProcessID > 0 and IMAGE.match(entry.szExeFile):
                found.append((int(entry.th32ProcessID), entry.szExeFile))
            ok = k32.Process32NextW(snap, ctypes.byref(entry))
    finally:
        k32.CloseHandle(snap)
    hosts = []
    for pid, name in sorted(found):
        path = None
        handle = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION, read-only
        if handle:
            try:
                size = wintypes.DWORD(1024)
                buf = ctypes.create_unicode_buffer(size.value)
                if k32.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
                    path = buf.value
            finally:
                k32.CloseHandle(handle)
        hosts.append(RunningHost(pid, name, path, _VERSION_READER[0](path) if path else None))
    return hosts


def file_version(path: str | os.PathLike | None) -> str | None:
    """FileVersion of an exe from its version resource (read from disk; the process is not touched)."""
    if not path or sys.platform != "win32":
        return None
    import ctypes
    from ctypes import wintypes
    ver = ctypes.WinDLL("version")
    ver.GetFileVersionInfoSizeW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD)]
    ver.GetFileVersionInfoW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
    ver.VerQueryValueW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_void_p),
                                   ctypes.POINTER(wintypes.UINT)]
    size = ver.GetFileVersionInfoSizeW(str(path), None)
    if not size:
        return None
    data = ctypes.create_string_buffer(size)
    if not ver.GetFileVersionInfoW(str(path), 0, size, data):
        return None
    ptr, length = ctypes.c_void_p(), wintypes.UINT()
    if not ver.VerQueryValueW(data, "\\", ctypes.byref(ptr), ctypes.byref(length)) or length.value < 52:
        return None
    fixed = (wintypes.DWORD * 13).from_address(ptr.value)
    ms, ls = fixed[2], fixed[3]
    return f"{ms >> 16}.{ms & 0xFFFF}.{ls >> 16}.{ls & 0xFFFF}"


def _installed() -> list[Path]:
    base = Path(os.environ.get("ProgramFiles") or r"C:\Program Files") / "Steinberg"
    try:
        return sorted(p for d in base.glob("Cubase *") if d.is_dir() for p in d.iterdir() if IMAGE.match(p.name))
    except OSError:
        return []


_PROCESS_SOURCE: list[Callable[[], list[RunningHost]]] = [_win_hosts]
_VERSION_READER: list[Callable[[str], str | None]] = [file_version]
_INSTALL_SOURCE: list[Callable[[], list[Path]]] = [_installed]


def set_process_source(fn: Callable[[], list[RunningHost]] | None) -> None:
    _PROCESS_SOURCE[0] = fn or _win_hosts


def set_version_reader(fn: Callable[[str], str | None] | None) -> None:
    _VERSION_READER[0] = fn or file_version


def set_install_source(fn: Callable[[], list[Path]] | None) -> None:
    _INSTALL_SOURCE[0] = fn or _installed


def enumerate_hosts() -> list[RunningHost]:
    try:
        return list(_PROCESS_SOURCE[0]())
    except Exception:  # noqa: BLE001 - a census failure must not take a tool down
        return []


def running_pids() -> list[int]:
    return [h.pid for h in enumerate_hosts()]


def _census_is_system() -> bool:
    """The process census is the real Toolhelp snapshot on Windows (so an empty list means no Cubase runs)."""
    return _PROCESS_SOURCE[0] is _win_hosts and sys.platform == "win32"


def _process_image313(pid: int) -> str | None:
    # Only a positive, live Cubase path can replace the system-wide snapshot.
    # No enumeration, pin mutation, or cross-call cache on this path. Query the
    # version separately just as discovery does. A denied or racing query goes
    # through the established census, never through a remembered image.
    if not _census_is_system() or type(pid) is not int or not 0 < pid <= 0xFFFFFFFF:
        return None
    import ctypes
    from ctypes import wintypes as w
    try:
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
        k.OpenProcess.restype = w.HANDLE
        k.QueryFullProcessImageNameW.argtypes = [w.HANDLE, w.DWORD, w.LPWSTR, ctypes.POINTER(w.DWORD)]
        k.QueryFullProcessImageNameW.restype = w.BOOL
        k.WaitForSingleObject.argtypes = [w.HANDLE, w.DWORD]
        k.WaitForSingleObject.restype = w.DWORD
        k.CloseHandle.argtypes = [w.HANDLE]
        k.CloseHandle.restype = w.BOOL
        handle = k.OpenProcess(0x00100000 | 0x1000, False, pid)  # SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            return None
        try:
            size = w.DWORD(1024)
            buf = ctypes.create_unicode_buffer(size.value)
            if (k.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)) and size.value
                    and IMAGE.fullmatch(Path(buf.value).name)
                    and k.WaitForSingleObject(handle, 0) == 258):  # WAIT_TIMEOUT = still running
                return buf.value
        finally:
            k.CloseHandle(handle)
    except (AttributeError, OSError, ValueError, OverflowError):
        pass
    return None


def confirmed_exit(pid: int) -> bool:
    """Only an invalid process ID or a signalled Windows process proves exit.

    This path observes one PID already verified by this live exchange's
    session. Denied access, a long render, hangs and missing events are
    inconclusive. Use no system-wide process enumeration or project query.
    """
    if not _census_is_system() or type(pid) is not int or not 0 < pid <= 0xffffffff:
        return False
    import ctypes
    from ctypes import wintypes as w
    try:
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
        k.OpenProcess.restype = w.HANDLE
        k.WaitForSingleObject.argtypes = [w.HANDLE, w.DWORD]
        k.WaitForSingleObject.restype = w.DWORD
        k.CloseHandle.argtypes = [w.HANDLE]
        k.CloseHandle.restype = w.BOOL
        ctypes.set_last_error(0)
        h = k.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE only
        if not h:
            return ctypes.get_last_error() == 87  # ERROR_INVALID_PARAMETER
        try:
            return k.WaitForSingleObject(h, 0) == 0
        finally:
            k.CloseHandle(h)
    except (AttributeError, OSError, OverflowError, ValueError):
        return False


def census_says_gone(pid: int) -> bool:
    """R11-C4: the census proves `pid` no longer runs - it lists Cubase processes but not this one, or it is the
    system census and lists none. A substitute census that lists nothing proves nothing (offline tests, no census)."""
    if _process_image313(pid) is not None:
        return False
    hosts = enumerate_hosts()
    if hosts:
        return pid not in {h.pid for h in hosts}
    return _census_is_system()


def installed_hosts() -> list[dict]:
    out = []
    for path in _INSTALL_SOURCE[0]():
        version = _VERSION_READER[0](str(path))
        out.append({"exe": str(path), "version": version, "known": version in host_caps.KNOWN})
    return out


def describe_running(host: RunningHost, **extra) -> HostDescriptor:
    caps = host_caps.for_version(host.file_version, host.exe_name) if host.file_version else None
    known = bool(caps and caps.known)
    reason = None
    if host.file_version is None:
        reason = f"could not read the file version of {host.exe_name}"
    elif not known:
        reason = caps.reason
    return HostDescriptor(product="Cubase", version=host.file_version, exe_name=host.exe_name, pid=host.pid,
                          profile=host_caps.profile_id(host.file_version), known=known, reason=reason,
                          exe_path=host.exe_path, **extra)


def describe_pid(pid: int | None, hosts: list[RunningHost] | None = None) -> HostDescriptor | None:
    if pid is None:
        return None
    if hosts is None and (path := _process_image313(pid)) is not None:
        try:
            current = RunningHost(pid, Path(path).name, path, _VERSION_READER[0](path))
        except Exception:
            # A substitute/version resource reader may have changed under us.
            # Keep the normal census and its error semantics as the fallback.
            pass
        else:
            return describe_running(current)
    for host in hosts if hosts is not None else enumerate_hosts():
        if host.pid == pid:
            return describe_running(host)
    return None


def _first(*values):
    for value in values:
        if value not in (None, ""):
            return value
    return None


def from_status(status: dict, *, mailbox: str | None = None,
                hosts: list[RunningHost] | None = None) -> HostDescriptor:
    """Descriptor for the host that answered `status`. Tolerant of the field names the native side settles on:
    a `host` object (profile/version/exe/sha256_16/known) or flat `host_*` fields."""
    block = status.get("host") if isinstance(status.get("host"), dict) else {}
    version = _first(block.get("version"), block.get("file_version"), status.get("host_version"),
                     status.get("host_file_version"))
    exe = _first(block.get("exe"), block.get("exe_name"), block.get("image"), status.get("host_exe"),
                 status.get("host_image"))
    profile = _first(block.get("profile"), block.get("profile_id"), status.get("host_profile"))
    known_flag = _first(block.get("known"), status.get("host_known"))
    sha = _first(block.get("sha256_16"), block.get("sha256_prefix"), block.get("exe_sha256"),
                 status.get("host_sha256"), status.get("host_sha256_16"))
    product = _first(block.get("product"), status.get("host_product")) or "Cubase"
    bridge_mailbox = _first(status.get("mailbox"), status.get("mailbox_path"), block.get("mailbox"))
    availability = _first(status.get("availability"), status.get("availability_summary"))
    if availability is None and isinstance(status.get("unavailable_on_this_host"), list):
        availability = {"unavailable": status["unavailable_on_this_host"]}
    pid = status.get("pid") if type(status.get("pid")) is int else None
    bound = status.get("send_slot_bound")
    common = {"bridge_build_id": status.get("build_id") if isinstance(status.get("build_id"), str) else None,
              "bridge_mode": status.get("bridge_mode") if isinstance(status.get("bridge_mode"), str) else None,
              "bridge_variant": status.get("bridge_variant") if isinstance(status.get("bridge_variant"), str) else None,
              "mailbox": str(bridge_mailbox or mailbox) if (bridge_mailbox or mailbox) else None}
    image = describe_pid(pid, hosts)
    support = host_edition.facts(status)
    if not sha and isinstance(block.get("sha256"), str):
        sha = block["sha256"][:16]
    if version is None and exe is None and profile is None and not support:
        # Legacy bridge (D156 and earlier): it reports no identity and only starts inside Cubase 15.0.30.287
        # (host_fingerprint.inc). Treat it exactly as before - unless the process image proves otherwise.
        if image is not None and image.version and image.version != host_caps.C15.version:
            return replace(image, known=False, source="process_image", **common,
                           reason=(f"a legacy bridge (no host identity) answered from {image.exe_name} "
                                   f"{image.version}; the legacy bridge supports Cubase 15.0.30.287 only"))
        return HostDescriptor(product="Cubase", version=host_caps.C15.version,
                              exe_name=(image.exe_name if image else host_caps.C15.exe_name), pid=pid,
                              profile=host_caps.C15.profile, known=True, source="legacy_bridge",
                              exe_path=image.exe_path if image else None, **common)
    caps = host_caps.for_version(version, exe)
    known = caps.known if known_flag is None else (known_flag is True and caps.known)
    reason = None
    if not known:
        reason = (block.get("unknown_reason") or block.get("reason") or status.get("host_reason")
                  or (caps.reason if not caps.known else f"the bridge reports Cubase {version} as unknown"))
    if support:
        known, reason = False, host_edition.message(support)
    if image is not None and image.version and version and image.version != version:
        known, reason = False, (f"the bridge reports Cubase {version} but the process image of pid {pid} is "
                                f"{image.exe_name} {image.version}")
    return HostDescriptor(product=str(product), version=version, exe_name=exe or (image.exe_name if image else None),
                          pid=pid, profile=profile or host_caps.profile_id(version), known=known, reason=reason,
                          exe_path=image.exe_path if image else None, exe_sha256_prefix=sha,
                          source="bridge_status", availability=availability if isinstance(availability, dict) else None,
                          send_slot_bound=bound if type(bound) is int else None, **common)


# --- the session pin -----------------------------------------------------------------------------------------
class HostPinMismatch(BridgeError):
    """Named protection: a reply came from a host other than the one this session is bound to."""

    code = PIN_CODE
    no_rerun = True

    def __init__(self, message: str, *, outcome: str = "not_submitted", request_id: int | None = None,
                 bound: HostDescriptor | None = None, other: HostDescriptor | None = None) -> None:
        super().__init__(message, outcome=outcome, request_id=request_id)
        self.bound, self.other = bound, other


class HostIdentityUndetermined(HostPinMismatch):
    """R10-C3 (CODEX P0-1/P0-2): a write would go out, but who receives it could not be confirmed (no answer to the
    identity check, no pid, a process outside the census). Nothing is sent; nothing is bound."""

    code = "host_identity_undetermined"


class HostRestarted(HostPinMismatch):
    """R11-C4 (R9-V9 PC-2): the bound Cubase is gone and a restarted process of the same build answers. The session
    now follows it, but this write was not sent: its targets were read from the earlier process."""

    code = "host_restarted"


_NO_ADOPT: ContextVar[bool] = ContextVar("cubase_host_no_adopt", default=False)


@contextmanager
def no_adopt() -> Iterator[None]:
    """Inside this scope a different host pid is never adopted (the automatic stale-read retry)."""
    token = _NO_ADOPT.set(True)
    try:
        yield
    finally:
        _NO_ADOPT.reset(token)


def _pin_message(bound: HostDescriptor, project_id: str | None, other: HostDescriptor | None, other_pid: int | None,
                 *, writes: bool, request_id: int | None, why: str, outcome: str = "unknown",
                 two_hosts: bool = False) -> str:
    """R11-C4 (R9-V9 PC-2): say what happened and the next step that fits it. "Quit the other Cubase" only when two
    processes really answer (the bound one still runs); a restart gets "re-read, then decide"."""
    who = other.label if other is not None and other.version else f"a Cubase with pid {other_pid}"
    head = (f"{PIN_CODE}: this session is bound to {bound.label}"
            + (f", project {project_id}" if project_id else "") + f", but {who} answered ({why}).")
    request = f" (request {request_id})" if request_id else ""
    if writes and outcome == "unknown":
        head += f" Write outcome unknown on that host: do not repeat this edit{request} blindly."
    elif writes:
        head += f" Nothing was sent to it or written by this call{request}."
    else:
        head += " Nothing from this call was used."
    if two_hosts:
        return head + (" Multiple hosts have answered this mailbox. Verify the 16 mailbox and call "
                       "cubase_status to identify the active host before continuing.")
    changed = other is not None and other.version and bound.version and other.version != bound.version
    if changed:
        return head + (f" Cubase {other.version} now answers the mailbox for Cubase {bound.version}. "
                       "Use the running version's own client, Python environment and bridge. "
                       "Verify the 16 mailbox and call cubase_status before continuing.")
    return head + (f" Cubase was restarted: pid {bound.pid} is no longer running. Next step: re-read the state you "
                   "need (cubase_status re-attaches this session; then the read tool for what you were editing), "
                   "then decide" + (" whether the edit is in place before repeating it." if writes and
                                    outcome == "unknown" else "."))


def _has_host_fields(reply: object) -> bool:
    return isinstance(reply, dict) and any(k in reply for k in
        ("host", "host_version", "host_file_version", "host_profile", "host_sha256", "host_sha256_16", "host_known"))


def _refused_before_write(reply: object) -> bool:
    """A write reply that says the host refused before changing anything (so a mismatched answerer wrote nothing)."""
    return (isinstance(reply, dict) and reply.get("ok") is not True
            and (reply.get("submitted") is False or reply.get("write_attempted") is False
                 or reply.get("executed") is False or reply.get("mutation_submitted") is False))


_PIN_SERIAL = count(1)


@dataclass
class HostPin:
    expected: str | None = None              # requested host from --host ("15", "16", or a full version)
    bound: HostDescriptor | None = None
    project_id: str | None = None
    shared_mailbox: bool = False             # evidence: two live hosts answered this mailbox
    history: list = field(default_factory=list)
    # R10-C3 (P1-1): the session owns its pin; the project cache is keyed by (serial, generation) and a new generation
    # starts at every explicit release or re-bind to another process, so no session reads another one's binding.
    serial: int = field(default_factory=lambda: next(_PIN_SERIAL))
    generation: int = 0
    root: str | None = None                  # normalised mailbox directory (set by register_pin)
    _lock: Lock = field(default_factory=Lock, repr=False, compare=False)

    __hash__ = object.__hash__               # identity semantics: usable in weak references / sets

    # -- state ------------------------------------------------------------------------------------------------
    def release(self) -> None:
        """Explicit re-attach (cubase_status): the next census binds to whichever host answers."""
        with self._lock:
            if self.bound is not None:
                self.history.append(("released", self.bound.label))
            self.bound, self.project_id, self.shared_mailbox = None, None, False
            self.generation += 1

    def brief(self) -> dict | None:
        if self.bound is None:
            return None
        out = self.bound.brief()
        if self.project_id:
            out["project_id"] = self.project_id
        return out

    def journal_tag(self) -> dict | None:
        b = self.bound
        return None if b is None else {"version": b.version, "profile": b.profile, "exe": b.exe_name}

    def session_caps(self) -> host_caps.HostCaps | None:
        """The capability record of THIS session: its bound host, else what it was started for (--host), else None
        (the process default applies, as before R10)."""
        if self.bound is not None:
            return self.bound.caps
        want = self.expected
        if not want:
            return None
        if want in host_caps.KNOWN:
            return host_caps.KNOWN[want]
        if "." not in want:
            majors = [c for v, c in host_caps.KNOWN.items() if v.split(".")[0] == want]
            return majors[0] if len(majors) == 1 else None
        return host_caps.unknown(want)

    def _matches_expected(self, d: HostDescriptor) -> bool:
        """R10-C3 (CODEX P1-1): a full or partial version (16.0.5.174, 16.0) matches only by its own components; only a
        bare major (16) matches any build of that major. A host whose version could not be read never matches an
        explicit request."""
        if not self.expected:
            return True
        if not d.version:
            return False
        want, have = self.expected.split("."), d.version.split(".")
        return have[:len(want)] == want

    def _expected_refusal(self, d: HostDescriptor, *, writes: bool) -> HostPinMismatch:
        if not d.version:
            return HostIdentityUndetermined(
                f"host_identity_undetermined: this server was started for Cubase {self.expected} (--host), but the "
                f"version of the Cubase answering its mailbox (pid {d.pid}) could not be read. "
                + ("Nothing was sent. " if writes else "Nothing from this call was used. ")
                + "Verify the Cubase 16 mailbox and CodexMultiBridge16.dll, then call cubase_status.",
                bound=None, other=d)
        return HostPinMismatch(
            f"{PIN_CODE}: this server was started for Cubase {self.expected} (--host), but "
            f"{d.label} answered its mailbox. " + ("Nothing was sent. " if writes else "Nothing from this call was used. ")
            + "Use the running version's own client, Python environment and bridge. "
            f"Verify the mailbox for Cubase {self.expected} before calling cubase_status.", bound=None, other=d)

    # -- checks -----------------------------------------------------------------------------------------------
    def observe(self, descriptor: HostDescriptor, project_id: str | None = None, *, writes: bool = False) -> None:
        """Census-level check (status reply + activation gate). Binds the first host, keeps the bound one, adopts a
        restarted same-build host, refuses any other. A refused identity is never bound (the pin stays empty)."""
        with self._lock:
            bound = self.bound
            if bound is None:
                if not self._matches_expected(descriptor):
                    raise self._expected_refusal(descriptor, writes=writes)
                self._bind(descriptor, project_id)
                return
            if descriptor.pid == bound.pid:
                # same process: keep the richer identity (bridge fields), track the project. R10-C3: the same pid
                # reporting another build is a conflict, never a silent replacement.
                if bound.version and descriptor.version and bound.version != descriptor.version:
                    why = (f"pid {bound.pid} now reports Cubase {descriptor.version}, but this session bound it as "
                           f"Cubase {bound.version}")
                elif not self._matches_expected(descriptor):
                    raise self._expected_refusal(descriptor, writes=writes)
                else:
                    self.bound = descriptor if descriptor.source == "bridge_status" or bound.source != "bridge_status" \
                        else replace(bound, bridge_build_id=descriptor.bridge_build_id or bound.bridge_build_id)
                    self.project_id = project_id or self.project_id
                    host_caps.set_active(self.bound.caps)
                    return
            else:
                why = self._why_not_adopt(bound, descriptor, writes=writes)
                if why is None:
                    self.history.append(("rebound_after_restart", bound.label, descriptor.label))
                    self.generation += 1
                    self._bind(descriptor, project_id)
                    return
        raise HostPinMismatch(_pin_message(bound, self.project_id, descriptor, descriptor.pid, writes=writes,
                                           request_id=None, why=why, outcome="not_submitted",
                                           two_hosts=self._two_hosts(bound, descriptor.pid)),
                              bound=bound, other=descriptor)

    def _identity_conflict(self, bound: HostDescriptor, reply: object) -> str | None:
        if not _has_host_fields(reply):
            return None
        try:
            reported = from_status(reply)
        except Exception:  # noqa: BLE001 - a malformed identity block is no identity
            return None
        if bound.version and reported.version and reported.version != bound.version:
            return (f"pid {bound.pid} now reports Cubase {reported.version}, but this session bound it as Cubase "
                    f"{bound.version}")
        return None

    def check_reply(self, pid: int, reply: dict, *, writes: bool, request_id: int | None) -> None:
        """Per-reply check (every main-lane and UI-lane reply). R10-C3 (CODEX P0-2): a write reply, or any reply inside
        an existing batch or the automatic retry, must come from the bound process; only a fresh pure read may be
        answered by a restarted process of the same build (the next census then re-binds)."""
        bound = self.bound
        if bound is None or bound.pid is None:
            return
        if pid == bound.pid:
            why = self._identity_conflict(bound, reply)
            if why is None:
                return
            other = from_status(reply)
        else:
            other = from_status(reply) if _has_host_fields(reply) else describe_pid(pid)
            why = self._why_not_adopt(bound, other or HostDescriptor("Cubase", None, None, pid, None, False),
                                      writes=writes, per_reply=True)
            if why is None:
                return  # pinned process gone, same build answered a fresh read: the census re-binds (restart)
        outcome = "unknown" if writes and not _refused_before_write(reply) else "not_submitted"
        raise HostPinMismatch(_pin_message(bound, self.project_id, other, pid, writes=writes,
                                           request_id=request_id, why=why, outcome=outcome,
                                           two_hosts=self._two_hosts(bound, pid)),
                              outcome=outcome, request_id=request_id, bound=bound, other=other)

    def before_write(self, session, command: str) -> None:
        """Main lane, before anything is published (R10-C3, CODEX P0-1). An explicit --host with no confirmed identity
        yet: one `status` read on the same session confirms who answers; a wrong or unreadable identity refuses the
        write with nothing sent and the pin left empty. Without --host the first answerer binds, as before."""
        self.guard_unscoped_write(command)
        if self.bound is not None:
            self._restart_precheck(session, command)
            return
        parent = getattr(getattr(session, "request", None), "parent", None)
        if not self.expected and not (isinstance(parent, Path) and parent.name.startswith("unknown_")):
            return
        from . import batch_scope
        op = command.partition(":")[0]
        try:
            with batch_scope.fresh_reads():
                status = session._exchange("status")
        except HostPinMismatch:
            raise
        except BridgeError as exc:
            raise HostIdentityUndetermined(
                f"host_identity_undetermined: this server was started for Cubase {self.expected} (--host) and no host "
                f"is bound yet; the identity check before {op} got no answer ({exc}). Nothing was sent. Recovery: call "
                "cubase_status.") from exc
        if not isinstance(status, dict) or status.get("ok") is not True or type(status.get("pid")) is not int:
            raise HostIdentityUndetermined(
                f"host_identity_undetermined: the identity check before {op} was not answered with a Cubase identity. "
                "Nothing was sent. Recovery: call cubase_status.")
        request = getattr(session, "request", None)
        descriptor = from_status(status, mailbox=str(request.parent) if isinstance(request, Path) else None)
        self.observe(descriptor, None, writes=True)
        self._check_known(descriptor)

    @staticmethod
    def _check_known(descriptor) -> None:
        if descriptor is not None and descriptor.known is not True:
            raise HostIdentityUndetermined(
                f"not_available_on_build: {descriptor.label}. {descriptor.reason or 'Unrecognized image.'} "
                "No edit was submitted.", bound=descriptor)

    def _two_hosts(self, bound: HostDescriptor, other_pid: object) -> bool:
        """Two processes really answer: the bound one still runs and another pid answered."""
        return other_pid != bound.pid and (self.shared_mailbox or bound.pid in running_pids())

    def _restart_precheck(self, session, command: str) -> None:
        """R11-C4 (R9-V9 PC-2): a bound session whose process the census no longer lists sends nothing before one
        fresh `status` read in this same call has re-identified who answers. The bound process answers -> the write
        goes on (the census missed it). A restarted same-build process -> the session follows it and this write is
        refused, nothing sent (its project / part / event targets came from the old process). Anything else ->
        refused with the cause."""
        bound = self.bound
        if bound is None or bound.pid is None or not census_says_gone(bound.pid):
            return
        from . import batch_scope
        op = command.partition(":")[0]
        nothing = f"Nothing was sent: {op} was not submitted."
        try:
            with batch_scope.fresh_reads():
                status = session._exchange("status")
        except HostPinMismatch as exc:
            other = exc.other
            raise HostPinMismatch(
                _pin_message(bound, self.project_id, other, other.pid if other else None, writes=True,
                             request_id=None, outcome="not_submitted",
                             why=(self._why_not_adopt(bound, other, writes=False) if other is not None else None)
                             or "another Cubase answered the identity check before this write",
                             two_hosts=self._two_hosts(bound, other.pid if other else None)),
                bound=bound, other=other) from exc
        except BridgeError as exc:
            raise HostIdentityUndetermined(
                f"host_identity_undetermined: {bound.label}, the Cubase this session was using, is no longer running, "
                f"and no Cubase answered the identity check before {op} ({exc}). {nothing} Next step: start Cubase "
                "(or wait until it has finished starting), call cubase_status, re-read the state you need, then "
                "decide.") from exc
        if not isinstance(status, dict) or status.get("ok") is not True or type(status.get("pid")) is not int:
            raise HostIdentityUndetermined(
                f"host_identity_undetermined: {bound.label} is no longer running and the identity check before {op} "
                f"was not answered with a Cubase identity. {nothing} Next step: call cubase_status, re-read the "
                "state you need, then decide.")
        request = getattr(session, "request", None)
        descriptor = from_status(status, mailbox=str(request.parent) if isinstance(request, Path) else None)
        self._check_known(descriptor)
        if descriptor.pid == bound.pid:
            return
        with self._lock:
            why = self._why_not_adopt(bound, descriptor, writes=False)
            if why is None and self.expected and not self._matches_expected(descriptor):
                why = f"this server was started for Cubase {self.expected} (--host)"
            if why is None:
                self.history.append(("rebound_after_restart", bound.label, descriptor.label))
                self.generation += 1
                self._bind(descriptor, None)
        if why is not None:
            raise HostPinMismatch(_pin_message(bound, self.project_id, descriptor, descriptor.pid, writes=True,
                                               request_id=None, why=why, outcome="not_submitted",
                                               two_hosts=self._two_hosts(bound, descriptor.pid)),
                                  bound=bound, other=descriptor)
        raise HostRestarted(
            f"host_restarted: Cubase was restarted - {bound.label} is no longer running and {descriptor.label} "
            f"(same build) now answers this session's mailbox. {nothing} Its targets (project, part and event IDs) "
            f"were read from the earlier process. This session now follows {descriptor.label}. Next step: re-read "
            "what you need (cubase_status / project_overview, or the read tool for what you were editing), then "
            "decide whether to make the edit again.", bound=bound, other=descriptor)

    def check_ui_target(self, pid: object, probe: dict) -> None:
        """UI lane, before a click / dialog answer / quit is published (R10-C3, CODEX P0-1/P0-2). The `ui_status`
        probe must answer with a pid; a bound session needs exactly its bound process (and its batch's process); an
        unbound session started with --host needs that build, read from the process image."""
        if type(pid) is not int:
            raise HostIdentityUndetermined(
                "host_identity_undetermined: the UI lane's identity check answered without a process id, so this "
                "click/answer could reach any Cubase. Nothing was sent. Recovery: call cubase_status.")
        bound = self.bound
        if bound is None:
            descriptor = from_status(probe) if _has_host_fields(probe) else describe_pid(pid)
            if descriptor is None:
                raise HostIdentityUndetermined(
                    f"host_identity_undetermined: the UI lane is served by pid {pid}, which is not among the running "
                    "Cubase processes this client can identify. Nothing was sent. Recovery: call cubase_status.")
            self._check_known(descriptor)
            self.observe(descriptor, None, writes=True)
            return
        self._check_known(bound)
        if _has_host_fields(probe):
            self._check_known(from_status(probe))
        from . import batch_scope
        scope = batch_scope.current()
        batch_pid = getattr(scope, "host_pid", None) if scope is not None and not scope.per_call else None
        why = None
        if pid != bound.pid:
            why = f"the UI lane is now served by pid {pid}"
        elif batch_pid not in (None, pid):
            why = f"this batch started on pid {batch_pid}"
        else:
            why = self._identity_conflict(bound, probe)
        if why is None:
            return
        other = from_status(probe) if _has_host_fields(probe) else describe_pid(pid)
        raise HostPinMismatch(_pin_message(bound, self.project_id, other, pid, writes=True, request_id=None,
                                           why=why, outcome="not_submitted", two_hosts=self._two_hosts(bound, pid)),
                              bound=bound, other=other)

    def guard_unscoped_write(self, command: str) -> None:
        """Before publishing: a write that carries no expected_pid could be executed by whichever host polls a shared
        mailbox. Refuse it (nothing sent) once two live hosts have been seen answering this mailbox."""
        self._check_known(self.bound)
        if not self.shared_mailbox or self.bound is None or "expected_pid=" in command:
            return
        raise HostPinMismatch(
            f"{PIN_CODE}: two Cubase processes have answered this session's mailbox, so "
            f"{command.partition(':')[0]} (which names no target pid) could run in the wrong one. Nothing was "
            f"sent. Recovery: quit the Cubase this session should not use, then call cubase_status.",
            bound=self.bound)

    # -- helpers ----------------------------------------------------------------------------------------------
    def _bind(self, d: HostDescriptor, project_id: str | None) -> None:
        self.bound, self.project_id = d, project_id
        host_caps.set_active(d.caps)   # process fallback only; calls inside a session scope read session_caps()

    def _why_not_adopt(self, bound: HostDescriptor, other: HostDescriptor, *, writes: bool,
                       per_reply: bool = False) -> str | None:
        alive = bound.pid in running_pids()
        if alive:
            self.shared_mailbox = True
            return f"pid {bound.pid} is still running, so two Cubase processes share this mailbox"
        if bound.version and other.version and bound.version != other.version:
            return f"host build changed from {bound.version} to {other.version}"
        if _NO_ADOPT.get():
            return "the host changed during an automatic retry, which never switches hosts"
        if writes:
            # R10-C3: a write keeps its target, also when the answer is the per-reply check (P0-2)
            return "a different Cubase process answered this write" if per_reply else "the host changed before a write"
        from . import batch_scope
        scope = batch_scope.current()
        if scope is not None and not scope.per_call and getattr(scope, "host_pid", None) not in (None, other.pid):
            return "the host changed inside a batch"
        return None


class _AmbiguousPin:
    """Two live sessions of this process registered the same mailbox directory and the caller named neither: a UI
    write cannot tell whose host it addresses, so it is refused before anything is sent (reads are unaffected)."""

    bound = None
    expected = "ambiguous"
    project_id = None

    def guard_unscoped_write(self, command: str) -> None:
        return None

    def check_ui_target(self, pid: object, probe: dict) -> None:
        raise HostIdentityUndetermined(
            "host_identity_undetermined: two MCP sessions in this process use this mailbox directory and this UI-lane "
            "call names neither. Nothing was sent.")

    def check_reply(self, *args, **kwargs) -> None:
        return None


_PINS: dict[str, list] = {}
_CURRENT_PIN: ContextVar[HostPin | None] = ContextVar("cubase_current_pin", default=None)


def _norm(root: Path) -> str:
    return os.path.normcase(str(Path(root).resolve()))


def register_pin(root: Path, pin: HostPin) -> None:
    """NativeMailbox registers its pin so a bare UI lane on the same mailbox finds it. R10-C3 (P1-1): a later session
    no longer replaces an earlier one; with two live sessions on one directory a bare lookup is ambiguous."""
    key = _norm(root)
    pin.root = key
    refs = [r for r in _PINS.get(key, []) if r() is not None and r() is not pin]
    refs.append(weakref.ref(pin))
    _PINS[key] = refs


def pin_for(root: Path):
    """The pin a UI lane on `root` must use: the pin of the session this call runs in (session_scope), else the one
    session registered on that directory, else _AmbiguousPin when several are."""
    try:
        key = _norm(root)
    except OSError:
        return None
    current = _CURRENT_PIN.get()
    if current is not None and current.root == key:
        return current
    live = [p for r in _PINS.get(key, []) if (p := r()) is not None]
    if not live:
        return None
    return live[0] if len(live) == 1 else _AmbiguousPin()


@contextmanager
def session_scope(pin: HostPin | None) -> Iterator[None]:
    """Bind this call (and everything it runs) to one session: its pin for bare UI lanes, its capability record for
    host_caps.active(). Entered by NativeMailbox.session() and by the MCP dispatcher."""
    if pin is None:
        yield
        return
    token = _CURRENT_PIN.set(pin)
    try:
        with host_caps.session_scope(pin.session_caps):
            yield
    finally:
        _CURRENT_PIN.reset(token)


def mailbox_for(base: Path, descriptor_or_profile: HostDescriptor | str | None) -> Path:
    """Native contract (R1-N1 1.4): Cubase 15 (Full profile, legacy mailbox) keeps today's directory; every other
    profile is served in `<base>/hosts/<profile>/` (e.g. hosts/c16_0_5_174); an unknown build in
    `hosts/unknown_<version>_<sha8>`, whose exact name only the bridge knows (see discover_profile_mailbox)."""
    profile = (descriptor_or_profile.profile if isinstance(descriptor_or_profile, HostDescriptor)
               else descriptor_or_profile)
    if not profile or profile == host_caps.C15.profile:
        return base
    return base / "hosts" / profile


DISCOVERY_FILE = "bridge-host.json"
_DISCOVERY_MAX_BYTES = 256 * 1024


def read_discovery(mailbox: Path | str, hosts: list[RunningHost] | None = None) -> dict | None:
    """R1-C2: `<mailbox>/bridge-host.json` (R1-N1 identity service) as {descriptor, pid_running, path}, else None.
    Tolerant: a missing, oversized, unreadable or non-object file is simply absent. Never sends anything."""
    path = Path(mailbox) / DISCOVERY_FILE
    try:
        if not path.is_file() or path.stat().st_size > _DISCOVERY_MAX_BYTES:
            return None
        doc = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError, UnicodeDecodeError):
        return None
    if not isinstance(doc, dict) or not isinstance(doc.get("host"), dict):
        return None
    hosts = enumerate_hosts() if hosts is None else hosts
    try:
        descriptor = replace(from_status(doc, mailbox=str(Path(mailbox)), hosts=hosts), source="bridge_host_file")
    except Exception:  # noqa: BLE001 - a malformed file must never take status down
        return None
    pid = descriptor.pid
    return {"descriptor": descriptor, "pid_running": pid is not None and any(h.pid == pid for h in hosts),
            "path": str(path)}


def discovery_brief(found: dict | None) -> dict | None:
    if not found:
        return None
    d: HostDescriptor = found["descriptor"]
    return {**d.brief(), "pid_running": found["pid_running"],
            "state": "live_process" if found["pid_running"] else "stale",
            "trust": "discovery only; the live status reply decides"}


def discover_profile_mailbox(base: Path, requested: str | None) -> Path | None:
    """Mailbox for a requested host. Known builds: their fixed directory. A version not in the matrix: the single
    `hosts/unknown_<version>_*` directory the bridge created (it writes bridge-host.json there), else None.
    R1-C2: with several such directories, the one whose bridge-host.json names a running Cubase of that version."""
    return selected_mailbox(base, resolve_requested(requested))


def selected_mailbox(base: Path, version: str | None) -> Path | None:
    """Use this selection for both the profile and the mailbox without repeating the build choice."""
    profile = requested_profile(version)
    if profile is None:
        return None
    caps = host_caps.KNOWN.get(version) or next((c for c in host_caps.KNOWN.values() if c.profile == profile), None)
    fallback = mailbox_for(base, profile) if caps else None
    label = caps.version if caps else version
    if not isinstance(label, str) or not re.fullmatch(r"[0-9]+(?:\.[0-9]+){3}", label):
        return fallback
    # Native host_profile.hpp replaces separators with underscores. Keep dotted directories from older clients too.
    root = base / "hosts"
    candidates = sorted({p for spelling in (label.replace(".", "_"), label)
                         for p in root.glob(f"unknown_{spelling}_*")
                         if p.is_dir() and not p.is_symlink() and not p.is_junction()})
    if not candidates:
        return fallback
    hosts = enumerate_hosts()
    pids = {h.pid for h in hosts if h.file_version == label}
    if caps and len(pids) != 1:
        return fallback
    active = []
    for p in candidates:
        entry = read_discovery(p, hosts)
        if not entry:
            continue
        d = entry["descriptor"]
        if d.known or d.version != label or d.pid not in pids or not entry["pid_running"]:
            continue
        # Never let a stale marker displace a recognized build's regular mailbox.
        if caps and d.profile != p.name:
            continue
        active.append(p)
    if len(active) == 1:
        return active[0]
    if not caps and len(candidates) == 1:
        return candidates[0]  # preserve legacy discoverability, a live status must still identify the server
    return fallback


def _builds_text() -> str:
    """Known, installed and running builds, for the --host refusal (file versions and the process list only)."""
    known = ", ".join(host_caps.KNOWN)
    try:
        installed = [f"{h['version'] or 'version unreadable'} ({h['exe']})" for h in installed_hosts()]
    except Exception:  # noqa: BLE001 - a listing failure must not hide the refusal itself
        installed = []
    running = [f"{h.file_version or 'version unreadable'} ({h.exe_name}, pid {h.pid})" for h in enumerate_hosts()]
    return (f"Known builds: {known}. Installed: {'; '.join(installed) or 'none found'}; "
            f"running now: {'; '.join(running) or 'none'}.")


def resolve_requested(requested: str | None) -> str | None:
    """`--host` value -> a bare major that names one build ("15", "16") or an exact full version ("16.0.5.174").
    R11-C4 (R9-V9 PC-1): a partial version (15.0, 16.0.5) is refused here, at startup: it used to map to a mailbox no
    bridge serves (`requested_profile`), so every call timed out. A bare major with no known build resolves to the
    single installed / running build of that major, else it is refused the same way.
    A resolved full version is kept when more than one build of that major is known."""
    if requested is None:
        return None
    text = str(requested).strip().removeprefix("Cubase").strip()
    forms = ("--host takes a bare major (15 or 16) or an exact full version a.b.c.d (e.g. 15.0.30.287, "
             "16.0.5.174)")
    # R16-C5 (R11-V10 F7-2): ASCII digits only; `\d` alone also accepts e.g. fullwidth digits.
    if re.fullmatch(r"\d+\.\d+\.\d+\.\d+", text, re.ASCII):
        return text
    if not re.fullmatch(r"\d+", text, re.ASCII):
        raise ValueError(f"--host {requested!r} is not accepted: {forms}; a partial version such as 15.0 or 16.0.5 "
                         f"names no single build. {_builds_text()}")
    # R16-C5 (R11-V10 F7-1): a bare major means the build of that major that is actually here. The single running
    # build wins, then the single installed build; the known build is the fallback only when none is found. Before,
    # any known build of the major won, so after an update (16.0.5 -> 16.0.10) `--host 16` named a mailbox nobody serves.
    running = {h.file_version for h in enumerate_hosts() if h.file_version and h.file_version.split(".")[0] == text}
    try:
        installed = {h["version"] for h in installed_hosts() if h["version"] and h["version"].split(".")[0] == text}
    except Exception:  # noqa: BLE001 - an unreadable install listing falls back to the process list / known build
        installed = set()
    for found in (running, installed):
        if len(found) == 1:
            version = next(iter(found))
            # Only abbreviate a build when that exact short name has a unique
            # round trip through requested_profile and HostPin.session_caps.
            known = [v for v in host_caps.KNOWN if v.split(".", 1)[0] == text]
            return text if known == [version] else version
        if len(found) > 1:
            raise ValueError(f"--host {requested!r} is not accepted: several Cubase {text} builds are "
                             f"{'running' if found is running else 'installed'} ({', '.join(sorted(found))}): give "
                             f"the exact one. {forms}. {_builds_text()}")
    if any(v.split(".")[0] == text for v in host_caps.KNOWN):
        return text
    raise ValueError(f"--host {requested!r} is not accepted: there is no Cubase {text} build this client knows, "
                     f"installed or running. {forms}. {_builds_text()}")


def requested_profile(requested: str | None) -> str | None:
    """Profile id for a requested host: exact known version, or (for a bare major only) the only known version of that
    major. R10-C3 (CODEX P1-1): an unknown full version is its own profile, never a known build's."""
    if requested is None:
        return None
    if requested in host_caps.KNOWN:
        return host_caps.KNOWN[requested].profile
    if "." in requested:
        return host_caps.profile_id(requested)
    majors = [c for v, c in host_caps.KNOWN.items() if v.split(".")[0] == requested]
    return majors[0].profile if len(majors) == 1 else host_caps.profile_id(requested)


__all__ = ["RunningHost", "HostDescriptor", "HostPin", "HostPinMismatch", "HostIdentityUndetermined", "HostRestarted", "PIN_CODE", "enumerate_hosts",
           "running_pids", "installed_hosts", "describe_running", "describe_pid", "from_status", "file_version",
           "set_process_source", "set_version_reader", "set_install_source", "no_adopt", "mailbox_for", "discover_profile_mailbox",
           "read_discovery", "discovery_brief", "DISCOVERY_FILE", "register_pin", "pin_for", "session_scope",
           "resolve_requested", "requested_profile"]
