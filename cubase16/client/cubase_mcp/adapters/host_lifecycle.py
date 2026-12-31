"""Cubase host discovery (15 verified; other builds via core/host_caps), detached launch, startup dialog diagnostics, and bridge readiness polling.

Designed for safe MCP stdio execution:
- Never inherits MCP stdin/stdout/stderr pipes (prevents JSON-RPC stream corruption).
- On Windows the local process provider owns cold starts, outside the MCP process tree.
- Never spawns a duplicate Cubase, nor a second Cubase version beside a running one (R1-C1).
- Detects Safe Mode / crash-recovery / license / audio-driver dialogs via lightweight Win32 EnumWindows.
- Optionally opens a .cpr project headlessly via Ticket 5 (`open_native_project`) once the bridge is ready.
"""

from __future__ import annotations

from collections.abc import Callable
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import subprocess
import sys
import time
from typing import Any

_DEFAULT_IMAGE_NAME = "Cubase15.exe"

# Modal dialogs that require human click and will NEVER dismiss themselves (fail-fast after 6s).
_HUMAN_ACTION_BLOCKERS: tuple[str, ...] = (
    "safe mode",
    "safe start",
    "安全模式",
    "选择工程文件夹",
    "select project folder",
    "set project folder",
    "此工程文件已被移动",
    "missing ports",
    "unmapped ports",
    "crash",
    "崩溃",
)

# Secondary startup dialogs (reported on timeout or offline status, excluding transient license checks).
_SECONDARY_BLOCKERS: tuple[str, ...] = (
    "activation manager",
    "elicenser",
    "audio driver",
    "asio",
)

# Project editing dialogs have specific captions. Match the whole caption so a
# Cubase project named like a dialog does not trip the blocker check.
_PROJECT_MODAL_TITLES = frozenset(("add track", "添加轨道"))
# Exact startup captions only. Never treat a running scanner or an ordinary
# project containing "plugin" as a dialog. Human choice only, no dismissal.
_SCAN_QUESTION_TITLES = frozenset(("扫描时插件无响应", "扫描时插件无响应。", "plug-in not responding during scan",
                                   "plug-in not responding during scanning", "plugin not responding during scan"))


# Normal transient startup progress windows that clear automatically.
_TRANSIENT_STARTUP_PATTERNS: tuple[str, ...] = (
    "checking license",
    "检查许可证",
    "initializing",
    "正在初始化",
)


def _requested_16(version: str | None) -> str | None:
    """Accept the same major / full-version aliases as --host, including a direct facade caller."""
    text = (version or "").strip().removeprefix("Cubase").strip()
    return text if text.split(".", 1)[0] == "16" else None


def _image_matches_16(path: Path, requested: str) -> bool:
    """Match both the process name used by the census and its FileVersion, even after an override."""
    from ..core import host_identity
    image = host_identity.IMAGE.fullmatch(path.name)
    if not image or image[1] not in (None, "16"):
        return False
    try:
        # Same version provider as installed_hosts and the running host census.
        actual = host_identity._VERSION_READER[0](str(path))
    except (OSError, ValueError):
        return False
    return (isinstance(actual, str) and actual.count(".") == 3 and actual.startswith("16.")
            and (requested == "16" or actual == requested))


def find_cubase_executable(override: str | Path | None = None, version: str | None = None) -> Path | None:
    """Locate the Cubase exe of `version` (default 15.0.30, as before) via explicit override, CUBASE_EXE_PATH,
    standard install dirs, or Windows Registry. R1-C1: names come from core/host_caps (Cubase 16 is `Cubase 16.exe`)."""
    from ..core import host_caps
    requested = _requested_16(version)
    version = requested or version
    caps = host_caps.KNOWN.get(version or "") or next(
        (c for v, c in host_caps.KNOWN.items() if version and v.split(".")[0] == version.split(".")[0]), host_caps.C15)
    exe_name, program_dir = caps.exe_name, caps.program_dir

    def candidate(path: Path) -> Path | None:
        if not path.is_file():
            return None
        if requested is None:
            return path
        try:
            path = path.resolve(strict=True)
        except OSError:
            return None
        return path if _image_matches_16(path, requested) else None

    candidates: list[Path] = []
    if override is not None:
        # An explicit path is authoritative. Never silently substitute a different installation.
        return candidate(Path(override))

    env_path = os.environ.get("CUBASE_EXE_PATH", "").strip()
    if env_path:
        candidates.append(Path(env_path))

    prog_files = os.environ.get("ProgramFiles", r"C:\Program Files")
    candidates.extend([
        Path(prog_files) / "Steinberg" / program_dir / exe_name,
        Path(r"C:\Program Files\Steinberg") / program_dir / exe_name,
    ])

    for cand in candidates:
        found = candidate(cand)
        if found is not None:
            return found

    # Fallback: check Windows Registry App Paths & Steinberg install key.
    if sys.platform == "win32":
        try:
            import winreg

            reg_queries = (
                (winreg.HKEY_LOCAL_MACHINE, rf"SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\{exe_name}", ""),
                (winreg.HKEY_LOCAL_MACHINE, rf"SOFTWARE\Steinberg\{program_dir}", "Path"),
            )
            for hive, subkey, value_name in reg_queries:
                try:
                    with winreg.OpenKey(hive, subkey) as key:
                        raw, _ = winreg.QueryValueEx(key, value_name)
                        if isinstance(raw, str) and raw.strip():
                            p = Path(raw.strip().strip('"'))
                            if p.is_dir():
                                p = p / exe_name
                            found = candidate(p)
                            if found is not None:
                                return found
                except OSError:
                    continue
        except ImportError:
            pass

    return None


def list_cubase_processes(image_name: str = _DEFAULT_IMAGE_NAME) -> list[int]:
    """Return running PIDs matching image_name (fast Win32 Toolhelp32 snapshot; zero subprocess spawn)."""
    if sys.platform != "win32":
        return []

    TH32CS_SNAPPROCESS = 0x00000002
    INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
    MAX_PATH = 260

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ProcessID", wintypes.DWORD),
            ("th32DefaultHeapID", ctypes.c_size_t),
            ("th32ModuleID", wintypes.DWORD),
            ("cntThreads", wintypes.DWORD),
            ("th32ParentProcessID", wintypes.DWORD),
            ("pcPriClassBase", wintypes.LONG),
            ("dwFlags", wintypes.DWORD),
            ("szExeFile", wintypes.WCHAR * MAX_PATH),
        ]

    kernel32 = ctypes.windll.kernel32
    kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32FirstW.restype = wintypes.BOOL
    kernel32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32NextW.restype = wintypes.BOOL
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if not snap or snap == INVALID_HANDLE_VALUE:
        return []

    target = image_name.casefold()
    pids: list[int] = []
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        ok = kernel32.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            if entry.szExeFile.casefold() == target and entry.th32ProcessID > 0:
                pids.append(int(entry.th32ProcessID))
            ok = kernel32.Process32NextW(snap, ctypes.byref(entry))
    finally:
        kernel32.CloseHandle(snap)
    return sorted(pids)


def inspect_process_windows(pids: list[int]) -> list[str]:
    """Return non-empty titles of visible top-level windows belonging to any PID in pids."""
    if sys.platform != "win32" or not pids:
        return []

    pid_set = set(pids)
    titles: list[str] = []
    user32 = ctypes.windll.user32

    WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def _callback(hwnd: int, _lparam: int) -> bool:
        if not user32.IsWindowVisible(hwnd):
            return True
        proc_id = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(proc_id))
        if int(proc_id.value) not in pid_set:
            return True
        length = user32.GetWindowTextLengthW(hwnd)
        if length > 0:
            buf = ctypes.create_unicode_buffer(length + 1)
            user32.GetWindowTextW(hwnd, buf, length + 1)
            text = buf.value.strip()
            if text and text not in titles:
                titles.append(text)
        return True

    try:
        user32.EnumWindows(WNDENUMPROC(_callback), 0)
    except OSError:
        return []
    return titles


def detect_human_action_blockers(window_titles: list[str]) -> list[str]:
    """Filter visible titles that require human interaction (e.g. Safe Mode) and will never auto-dismiss."""
    matches: list[str] = []
    for title in window_titles:
        low = title.casefold()
        if low in _SCAN_QUESTION_TITLES or any(pat in low for pat in _HUMAN_ACTION_BLOCKERS):
            matches.append(title)
    return matches


def detect_blocking_dialogs(window_titles: list[str]) -> list[str]:
    """Detect modal blockers among visible top-level titles already scoped to the Cubase process."""
    matches: list[str] = []
    for title in window_titles:
        low = title.casefold()
        if any(pat in low for pat in _TRANSIENT_STARTUP_PATTERNS):
            continue
        if low in _PROJECT_MODAL_TITLES or low in _SCAN_QUESTION_TITLES or any(pat in low for pat in (*_HUMAN_ACTION_BLOCKERS, *_SECONDARY_BLOCKERS)):
            matches.append(title)
    return matches


def _create_local_process(argv: list[str], cwd: Path) -> int:
    """Use the local Windows process provider. No shell parsing or MCP handle inheritance."""
    from win32com.client import GetObject

    service = GetObject(r"winmgmts:\\.\root\cimv2")
    startup = service.Get("Win32_ProcessStartup").SpawnInstance_()
    # Break away from the provider's quota job as well. No console or shared Ctrl+C group.
    startup.CreateFlags = (subprocess.CREATE_BREAKAWAY_FROM_JOB | subprocess.CREATE_NEW_PROCESS_GROUP
                           | subprocess.DETACHED_PROCESS)
    process = service.Get("Win32_Process")
    args = process.Methods_("Create").InParameters.SpawnInstance_()
    args.CommandLine = subprocess.list2cmdline([os.path.abspath(argv[0]), *argv[1:]])
    args.CurrentDirectory = os.path.abspath(cwd)
    args.ProcessStartupInformation = startup
    result = process.ExecMethod_("Create", args)
    if result.ReturnValue or not result.ProcessId:
        raise OSError(f"Win32_Process.Create returned {result.ReturnValue}, PID {result.ProcessId}")
    return int(result.ProcessId)


def _spawn_detached(argv: list[str], cwd: Path) -> int:
    """Never fall back to an MCP child: even job breakaway leaves it in the client's process tree."""
    if sys.platform == "win32":
        try:
            import pythoncom  # pywin32 is already required by the Windows MCP SDK
            import winerror

            # MCP sync tools run on worker threads. Balance only our own COM initialization.
            initialized = False
            try:
                pythoncom.CoInitializeEx(pythoncom.COINIT_APARTMENTTHREADED)
                initialized = True
            except pythoncom.com_error as exc:
                if exc.hresult != winerror.RPC_E_CHANGED_MODE:
                    raise
            try:
                return _create_local_process(argv, cwd)
            finally:
                if initialized:
                    pythoncom.CoUninitialize()
        except Exception as exc:
            raise RuntimeError(
                f"Could not confirm an independent Cubase launch ({exc}). Check cubase_status first. "
                "If Cubase is not running, open it from Windows and reconnect with cubase_status."
            ) from exc
    base_kwargs: dict[str, Any] = {
        "cwd": str(cwd),
        "stdin": subprocess.DEVNULL,
        "stdout": subprocess.DEVNULL,
        "stderr": subprocess.DEVNULL,
        "close_fds": True,
    }
    proc = subprocess.Popen(argv, **base_kwargs)
    return int(proc.pid)


def _same_windows_path(a: str | None, b: str | None) -> bool:
    if not a or not b:
        return False
    try:
        return os.path.normcase(os.path.normpath(a)) == os.path.normcase(os.path.normpath(b))
    except ValueError:
        return a.casefold() == b.casefold()


def _project_open16_blocker(st: dict, expected_pids: list[int], version: str, path: Path) -> str | None:
    """Select the existing lifecycle route. Its own fresh checks still decide whether to open."""
    if st.get("host_compatibility"):
        return st.get("actionable_hint") or "The connected bridge is read only."
    return _answer16_problem(st, expected_pids, version) or _open16_problem(st, path)


def _answer16_problem(st, expected_pids, version):
    pid = st.get("cubase_pid")
    if type(pid) is not int or pid <= 0 or expected_pids and pid not in expected_pids:
        return "The answering process could not be confirmed as the target Cubase instance."
    host = st.get("host") or {}
    reported = host.get("version")
    if reported and not (reported == version or version == "16" and str(reported).startswith("16.")):
        return "The answering Cubase version differs from the requested build."
    return None


def _open16_problem(st, path):
    from ..core import host16_contract, host16_lifecycle
    features = (st.get("read_chain") or {}).get("project_features") or {}
    if features.get("lifecycle_trial_build") is True and not host16_contract.native_documents(features):
        if features.get("open_project") is not True or features.get("native_open") is not True:
            return "This trial does not advertise a native open."
        try:
            # Lexical check only. project_switch checks file identity, content, and project scope.
            host16_lifecycle._sandbox_project(host16_contract.sandbox_path(), path)
        except host16_lifecycle.Refusal as e:
            return e.why
        return None
    if (features.get("native_documents_v1") is True and features.get("open_project") is True
            and features.get("native_open") is True and features.get("open_compare_v1") is True):
        configured = host16_contract.sandbox_path()
        if configured:
            try:
                host16_lifecycle._sandbox_project(configured, path)
            except host16_lifecycle.Refusal as e:
                return e.why
        return None
    if (st.get("build_id") in host16_lifecycle.OPEN_BUILDS
            and ((st.get("capabilities") or {}).get("headless_project_open") is True
                 or features.get("open_project") is True)):
        return None
    return "Project open is unavailable for this Cubase 16 bridge."


def launch_cubase_host(
    *,
    probe_status: Callable[[float], dict[str, Any]],
    open_project: Callable[[str], dict[str, Any]] | None = None,
    executable_path: str | Path | None = None,
    project_path: str | None = None,
    wait_for_bridge: bool = True,
    timeout_seconds: float = 120.0,
    poll_interval_seconds: float = 0.5,
    checkpoint: Callable[[], None] | None = None,
    _find_exe: Callable[[str | Path | None], Path | None] = find_cubase_executable,
    _list_pids: Callable[[str], list[int]] = list_cubase_processes,
    _list_windows: Callable[[list[int]], list[str]] = inspect_process_windows,
    _spawn: Callable[[list[str], Path], int] = _spawn_detached,
    _sleep: Callable[[float], None] = time.sleep,
    _monotonic: Callable[[], float] = time.monotonic,
    _list_hosts: Callable[[], list] | None = None,
    host_label: str = "Cubase 15",
    requested_version: str | None = None,
) -> dict[str, Any]:
    """Launch this session's Cubase (if not running), wait until CodexMultiBridge.dll answers, and optionally open a .cpr.

    R1-C1: `_list_hosts` returns every running Cubase (core/host_identity descriptors). If another Cubase build runs
    and this session's build does not, nothing is spawned (named protection `other_cubase_running`): two Cubase
    versions would compete for audio/MIDI devices and the user is working in the other one."""
    if type(timeout_seconds) not in (int, float) or not 5.0 <= float(timeout_seconds) <= 300.0:
        raise ValueError("timeout_seconds must be between 5 and 300.")
    if type(poll_interval_seconds) not in (int, float) or not 0.1 <= float(poll_interval_seconds) <= 5.0:
        raise ValueError("poll_interval_seconds must be between 0.1 and 5.0.")

    resolved_cpr: Path | None = None
    if project_path is not None:
        cleaned = project_path.strip()
        if not cleaned or not cleaned.lower().endswith(".cpr"):
            raise ValueError("project_path must point to an existing .cpr file.")
        resolved_cpr = Path(cleaned)
        if not resolved_cpr.is_absolute() or not resolved_cpr.is_file():
            raise ValueError(f"Project file does not exist or is not an absolute path: {project_path!r}.")

    t0 = _monotonic()
    requested16 = _requested_16(requested_version or host_label)
    bridge_label = "CodexMultiBridge16.dll" if requested16 else "CodexMultiBridge.dll"
    if requested16 and host_label == "Cubase 15":
        host_label = f"Cubase {requested16}"
    if requested16 and _find_exe is find_cubase_executable:
        exe_probe = _find_exe(executable_path, version=requested16)
    else:
        exe_probe = _find_exe(executable_path)
    image_name = exe_probe.name if exe_probe is not None else ("Cubase 16.exe" if requested16 else _DEFAULT_IMAGE_NAME)
    existing_pids = _list_pids(image_name)

    def other_host():
        if _list_hosts is None:
            return None
        others = [h for h in _list_hosts() if getattr(h, "pid", None) not in existing_pids]
        if not others:
            return None
        labels = ", ".join(getattr(h, "label", str(getattr(h, "pid", h))) for h in others)
        return {
            "status": "other_cubase_running",
            "launched": False,
            "connected": False,
            "retryable": False,
            "other_hosts": [h.brief() if hasattr(h, "brief") else h for h in others],
            "executable": str(exe_probe) if exe_probe is not None else None,
            "elapsed_seconds": round(_monotonic() - t0, 2),
            "actionable_hint": (
                f"Not launched: {labels} is running and this session is for {host_label}. Starting a second "
                "Cubase version beside it is not done automatically. Use the running version's own client, "
                "Python environment and bridge, or wait until the user is finished."),
        }

    # A copied --mailbox argument might refer to 15. When only another host is running
    # there is no reason to send even the initial status request.
    if requested16 and not existing_pids and (busy := other_host()):
        return busy

    def mismatch(st, pids, pid=None, opened=None):
        if not requested16:
            return None
        problem = _answer16_problem(st, pids, requested16)
        if not problem:
            return None
        result = dict(status="host_mismatch", connected=False, launched=pid is not None,
                      spawned_pid=pid, process_pids=pids, actual_pid=st.get("cubase_pid"),
                      actual_version=(st.get("host") or {}).get("version"), retryable=False,
                      elapsed_seconds=round(_monotonic() - t0, 2), actionable_hint=problem)
        if opened is not None:
            result.update(project_open=opened, automatic_retry_allowed=False, do_not_replay=True)
        elif resolved_cpr is not None:
            result["project_open"] = dict(status="skipped", outcome="not_submitted", reason=problem)
        return result

    def describe_goal(result):
        # The process can be healthy even if a requested document is not open.
        if not requested16 or resolved_cpr is None:
            return result
        opened = result.get("project_open") or {}
        same = _same_windows_path(result.get("document_path"), str(resolved_cpr))
        reached = (same and result.get("active_project") is True and
                   (not opened or opened.get("status") == "applied"))
        result.update(project_opened=reached, host_status=result["status"])
        if not reached:
            result.update(status="incomplete", actionable_hint=(
                opened.get("recovery") or opened.get("reason") or
                "Cubase answered, but the requested .cpr is not confirmed active. Check cubase_status before continuing."))
            if opened.get("outcome") == "not_submitted" and not opened.get("submitted"):
                result["outcome"] = "not_submitted"
            else:
                result.update(automatic_retry_allowed=False, do_not_replay=True)
        return result

    def maybe_open(st, pids, timeout, unavailable):
        if resolved_cpr is None or _same_windows_path(st.get("document_path"), str(resolved_cpr)):
            return st, None
        if requested16:
            reason = _project_open16_blocker(st, pids, requested16, resolved_cpr)
            if reason or open_project is None:
                return st, {"status": "skipped", "outcome": "not_submitted", "reason": reason or unavailable}
        elif open_project is None or (st.get("capabilities") or {}).get("headless_project_open") is not True:
            return st, {"status": "skipped",
                        "reason": st.get("actionable_hint") if st.get("host_compatibility") else unavailable}
        opened = open_project(str(resolved_cpr))
        return probe_status(timeout), opened

    # 1. Quick check: is the native bridge already live?
    initial_probe_timeout = 1.5 if existing_pids else 0.4
    st = probe_status(initial_probe_timeout)
    if checkpoint is not None:
        checkpoint()
    if st.get("connected") is True:
        if problem := mismatch(st, existing_pids):
            return problem
        st, opened_info = maybe_open(st, existing_pids, 2.0,
                                     "Loaded bridge does not advertise open_native_project (Ticket 5); open the .cpr in Cubase.")
        if problem := mismatch(st, existing_pids, opened=opened_info):
            return problem
        out: dict[str, Any] = {
            "status": "already_running",
            "launched": False,
            "elapsed_seconds": round(_monotonic() - t0, 2),
            "executable": str(exe_probe) if exe_probe is not None else None,
            **st,
        }
        if opened_info is not None:
            out["project_open"] = opened_info
        return describe_goal(out)

    if st.get("reason") == "unsupported_host_image" and existing_pids:
        return {**st, "status": "unsupported_host_image", "launched": False,
                "elapsed_seconds": round(_monotonic() - t0, 2)}

    # 2. Decide whether to spawn or attach to an already-starting Cubase process.
    launched = False
    spawned_pid: int | None = None
    exe_used: Path | None = exe_probe

    if not existing_pids:
        # Cubase may have started from the desktop while the mailbox probe ran.
        existing_pids = _list_pids(image_name)
    if not existing_pids and (busy := other_host()):
        return busy
    deferred = bool(requested16 and existing_pids and resolved_cpr is not None)
    if not existing_pids:
        if exe_used is None:
            if requested16:
                raise FileNotFoundError(
                    f"Could not verify a matching Cubase {requested16} executable. Check its path and FileVersion "
                    "in executable_path, --cubase-exe or CUBASE_EXE_PATH. Nothing was launched.")
            raise FileNotFoundError(
                f"Could not locate the {host_label} executable. Pass `executable_path`, set `CUBASE_EXE_PATH`, "
                "or start the MCP server with `--cubase-exe`."
            )
        if exe_used.suffix.lower() != ".exe":
            raise ValueError(f"executable_path must be an .exe file, got: {exe_used}")
        # Ordinary launches retain the direct project argument when not waiting for a bridge.
        argv = [str(exe_used)]
        if requested16 and not _image_matches_16(exe_used, requested16):
            raise ValueError(f"The selected executable no longer identifies Cubase {requested16}. Nothing was launched.")
        if resolved_cpr is not None and not wait_for_bridge:
            if requested16:
                from ..core import host16_contract, host16_lifecycle
                # Trial CPRs must go through project_switch *after* a bridge identifies itself.
                deferred = not host16_lifecycle.OPEN_BUILDS or bool(host16_contract.sandbox_path())
            if not deferred:
                argv.append(str(resolved_cpr))
        spawned_pid = _spawn(argv, exe_used.parent)
        launched = True

    if not wait_for_bridge:
        return {
            "status": "launched" if launched else "already_starting",
            "launched": launched,
            "connected": False,
            "spawned_pid": spawned_pid,
            "process_pids": [spawned_pid] if spawned_pid is not None else existing_pids,
            "executable": str(exe_used) if exe_used is not None else None,
            "elapsed_seconds": round(_monotonic() - t0, 2),
            "actionable_hint": f"{host_label} is starting. Call `cubase_status` once the splash screen/Hub finishes loading.",
            **({"project_open": {"status": "deferred", "outcome": "not_submitted",
                                 "reason": "The project path was not sent. After connecting, use "
                                           "project_switch(open_path=...) on the connected host."}}
               if deferred else {}),
        }

    # At this stage no project path has been sent: the direct-argument case
    # returned above. Opening is possible only after a positive host match.
    def waiting16():
        if not requested16:
            return {}
        fields = dict(bridge_name=bridge_label, retryable=False, automatic_retry_allowed=False)
        if resolved_cpr is not None:
            fields.update(project_opened=False, project_open={
                "status": "skipped", "outcome": "not_submitted",
                "reason": "Cubase did not connect. The project open request was not sent."})
        return fields

    # 3. Poll until CodexMultiBridge.dll answers `status` (or fail-fast on Safe Mode / early exit).
    deadline = t0 + float(timeout_seconds)
    saw_process = bool(existing_pids) or (spawned_pid is not None)
    last_pids: list[int] = list(existing_pids) or ([spawned_pid] if spawned_pid is not None else [])
    last_windows: list[str] = []
    last_blockers: list[str] = []
    human_blocker_since: float | None = None
    _BLOCKER_FAST_FAIL_SEC = 6.0
    # Give fresh launches a brief grace window before probing the mailbox so the DLL initializes cleanly.
    if launched:
        if checkpoint is not None:
            checkpoint()
        _sleep(min(2.0, float(poll_interval_seconds) * 2.0))

    while _monotonic() < deadline:
        if checkpoint is not None:
            checkpoint()

        now_t = _monotonic()
        current_pids = _list_pids(image_name)
        if current_pids:
            saw_process = True
            last_pids = current_pids
            last_windows = _list_windows(current_pids)
            last_blockers = detect_blocking_dialogs(last_windows)
            human_blockers = detect_human_action_blockers(last_windows)
            if human_blockers:
                if human_blocker_since is None:
                    human_blocker_since = now_t
            else:
                human_blocker_since = None
        elif saw_process and (now_t - t0) > 5.0:
            # Cubase process disappeared after launch -> fail fast!
            return {
                **waiting16(),
                "status": "exited_early",
                "launched": launched,
                "connected": False,
                "retryable": False,
                "spawned_pid": spawned_pid,
                "process_pids": [],
                "executable": str(exe_used) if exe_used is not None else None,
                "elapsed_seconds": round(now_t - t0, 2),
                "visible_windows": last_windows,
                "blocking_dialogs": last_blockers,
                "actionable_hint": f"{host_label} exited before {bridge_label} came online. Check Cubase crash logs or start it manually once.",
            }

        remaining = deadline - _monotonic()
        if remaining <= 0:
            break
        st = probe_status(min(1.5, max(0.3, remaining)))
        if st.get("reason") == "unsupported_host_image" and not st.get("connected"):
            return {**st, "status": "unsupported_host_image", "launched": launched,
                    "spawned_pid": spawned_pid, "elapsed_seconds": round(_monotonic() - t0, 2)}
        if st.get("connected") is True:
            if checkpoint is not None:
                checkpoint()
            targets = [spawned_pid] if launched else existing_pids
            if problem := mismatch(st, targets, spawned_pid):
                return problem
            st, opened_info = maybe_open(st, targets, 2.5,
                                         "Bridge connected without open_native_project; open the .cpr manually.")
            if problem := mismatch(st, targets, spawned_pid, opened_info):
                return problem
            out = {
                "status": "ready",
                "launched": launched,
                "spawned_pid": spawned_pid,
                "executable": str(exe_used) if exe_used is not None else None,
                "elapsed_seconds": round(_monotonic() - t0, 2),
                **st,
            }
            if opened_info is not None:
                out["project_open"] = opened_info
            return describe_goal(out)

        # Fail fast if a human-action modal (like Safe Mode) stays on screen >= 6s instead of burning the whole timeout!
        if human_blocker_since is not None and (_monotonic() - human_blocker_since) >= _BLOCKER_FAST_FAIL_SEC:
            return {
                **waiting16(),
                "status": "blocked_by_dialog",
                "launched": launched,
                "connected": False,
                "retryable": False,
                "spawned_pid": spawned_pid,
                "process_pids": last_pids,
                "executable": str(exe_used) if exe_used is not None else None,
                "elapsed_seconds": round(_monotonic() - t0, 2),
                "visible_windows": last_windows,
                "blocking_dialogs": last_blockers,
                "actionable_hint": (
                    f"{host_label} (PID {last_pids}) is blocked on a modal startup dialog requiring human action: "
                    f"{last_blockers}. Dismiss it in Cubase (choose Normal Start — do NOT disable third-party plugins in Safe Mode), "
                    "then call `cubase_status`."
                ),
            }

        _sleep(min(float(poll_interval_seconds), max(0.05, deadline - _monotonic())))

    # 4. Timed out waiting for bridge readiness — return rich diagnostics (including Safe Mode detection!).
    if last_blockers:
        hint = (
            f"{host_label} is running (PID {last_pids}), but a startup dialog appears to be blocking initialization: "
            f"{last_blockers}. Dismiss it in Cubase (avoid 'Disable third-party plugins' in Safe Mode), then call `cubase_status`."
        )
    elif requested16 and last_pids and any(t.strip().casefold() == "cubase" for t in last_windows):
        hint = (
            f"{host_label} is running (PID {last_pids}). {bridge_label} has not answered. "
            "A window titled Cubase is visible. Its title alone does not identify the reason. "
            "Check that window first, then use cubase_status. Do not launch a second copy."
        )
    elif last_pids:
        hint = (
            f"{host_label} is running (PID {last_pids}), but {bridge_label} did not answer within {timeout_seconds:.0f}s. "
            "It may still be scanning VST plugins or waiting on a modal dialog. Call `cubase_status` shortly or inspect the Cubase window."
        )
    else:
        hint = (
            f"{host_label} did not stay running and the bridge did not respond within {timeout_seconds:.0f}s. "
            f"Verify the {host_label} installation and {bridge_label}."
        )

    return {
        **waiting16(),
        "status": "timeout",
        "launched": launched,
        "connected": False,
        "spawned_pid": spawned_pid,
        "process_pids": last_pids,
        "executable": str(exe_used) if exe_used is not None else None,
        "elapsed_seconds": round(_monotonic() - t0, 2),
        "visible_windows": last_windows,
        "blocking_dialogs": last_blockers,
        "actionable_hint": hint,
    }
