"""Explain a missing 15.0.30 bridge without asking an unqualified host to execute a command.

Identity is evidence about the file at a running process's image path.
Only the native bridge decides whether it may attach to the loaded image.
"""
from functools import lru_cache
from hashlib import file_digest
import os
from pathlib import Path

# This fingerprint matches the production gate, not the process name or the product version string.
SUPPORTED = "15.0.30.287"
EXPECTED_SHA256 = "8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763"


def _image(pid):
    if os.name != "nt" or type(pid) is not int or pid <= 0:
        return None
    import ctypes as c
    from ctypes import wintypes as w
    k = c.WinDLL("kernel32", use_last_error=True)
    k.OpenProcess.argtypes = (w.DWORD, w.BOOL, w.DWORD)
    k.OpenProcess.restype = w.HANDLE
    k.QueryFullProcessImageNameW.argtypes = (w.HANDLE, w.DWORD, w.LPWSTR, c.POINTER(w.DWORD))
    k.QueryFullProcessImageNameW.restype = w.BOOL
    k.CloseHandle.argtypes = (w.HANDLE,)
    handle = k.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return None
    try:
        name, count = c.create_unicode_buffer(32768), w.DWORD(32768)
        if k.QueryFullProcessImageNameW(handle, 0, name, c.byref(count)):
            return Path(name.value)
    finally:
        k.CloseHandle(handle)
    return None


def _version(path):
    try:
        import win32api
        info = win32api.GetFileVersionInfo(str(path), "\\")
        hi, lo = info["FileVersionMS"], info["FileVersionLS"]
        return f"{hi >> 16}.{hi & 65535}.{lo >> 16}.{lo & 65535}"
    except Exception:  # Optional on systems without version resources or pywin32
        return None


def _key(stat):
    return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns


@lru_cache(maxsize=8)
def _digest(path, key):
    with path.open("rb") as fh:
        # The Windows path and handle APIs can expose different ctime epochs.
        # Compare common identity fields, then check each clock against its own source.
        before = _key(os.fstat(fh.fileno()))
        if before[:4] != key[:4]:
            raise OSError("image changed before hashing")
        digest = file_digest(fh, "sha256").hexdigest()
        version = _version(path)
        if _key(os.fstat(fh.fileno())) != before or _key(path.stat()) != key:
            raise OSError("image changed while hashing")
    return digest, version


def disconnected_image(pids):
    """Only used on a failed handshake with a single process. Missing evidence is not a mismatch."""
    if len(pids) != 1:
        return {}
    try:
        path = _image(pids[0])
        if not path or path.name.casefold() != "cubase15.exe":
            return {}
        sha, version = _digest(path, _key(path.stat()))
    except (OSError, ValueError, OverflowError, AttributeError):
        return {}
    record = {"source": "process_image_file", "pid": pids[0], "version": version, "sha256": sha,
              "supported_version": SUPPORTED, "supported_sha256": EXPECTED_SHA256,
              "matches": sha == EXPECTED_SHA256}
    return {"host_image": record}


def mismatch_hint(info):
    image = info.get("host_image") or {}
    if image.get("matches") is not False:
        return None
    return (f"The file for Cubase PID {image['pid']} ({image.get('version') or 'version unavailable'}, "
            f"SHA-256 {image['sha256']}) does not match the supported Cubase Pro {SUPPORTED} Windows build. "
            "Use a matching bridge and host. A different fingerprint cannot enable edits.")
