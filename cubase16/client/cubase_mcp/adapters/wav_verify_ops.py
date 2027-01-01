"""Detached WAV export baseline and structural integrity verification (RE-P0-02.3).

Integrates the WAV verification contract:
- Captures pre-export absence baseline on a fresh `.wav` path in an existing directory.
- Refuses to adopt pre-existing files even if overwritten later (`PREEXISTING_REFUSED`).
- Reads the finished file with strict stability checks (`lstat`/`fstat` size + mtime/ctime match)
  and strict RIFF/WAVE PCM (8/16/24/32-bit) or IEEE float (32/64-bit) structural validation.
- Always keeps `host_success_verified: False` — file completeness never impersonates Cubase job authority.
"""

from __future__ import annotations

from dataclasses import dataclass
from hashlib import sha256
import os
from pathlib import Path
import stat
import struct
from typing import Any, Literal
import uuid

TerminalSignal = Literal["UNKNOWN", "COMPLETED", "CANCELED", "FAILED"]


def parse_wav_info(data: bytes) -> dict[str, Any]:
    """Validate standard RIFF/WAVE PCM or IEEE float structure and return audio metadata."""
    if len(data) < 12 or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("Not a standard RIFF/WAVE file.")
    if struct.unpack_from("<I", data, 4)[0] + 8 != len(data):
        raise ValueError("RIFF length mismatch (truncated or trailing bytes).")
    pos, fmt, payload = 12, None, None
    while pos < len(data):
        if len(data) - pos < 8:
            raise ValueError("Truncated RIFF chunk header.")
        tag, size = struct.unpack_from("<4sI", data, pos)
        start = pos + 8
        pos = start + size + (size & 1)
        if pos > len(data):
            raise ValueError("Truncated RIFF chunk payload or odd-byte padding.")
        if tag == b"fmt ":
            if fmt is not None or size < 16 or payload is not None:
                raise ValueError("Invalid or duplicate fmt chunk.")
            fmt = struct.unpack_from("<HHIIHH", data, start)
            if fmt[0] == 0xFFFE and size >= 40:  # WAVE_FORMAT_EXTENSIBLE (e.g. 32-bit int / 64-bit float exports)
                fmt = (struct.unpack_from("<H", data, start + 24)[0],) + fmt[1:]
        elif tag == b"data":
            if fmt is None or payload is not None:
                raise ValueError("Invalid data chunk ordering or duplicate data chunk.")
            payload = (start, size)
    if fmt is None or payload is None:
        raise ValueError("Missing fmt or data chunk.")
    code, channels, rate, bitrate, align, bits = fmt
    if not ((code == 1 and bits in (8, 16, 24, 32)) or (code == 3 and bits in (32, 64))):
        raise ValueError("Unsupported WAV encoding (only standard PCM 8/16/24/32 and IEEE float 32/64 supported).")
    if not channels or not rate or align != channels * (bits // 8) or bitrate != rate * align:
        raise ValueError("Invalid WAV format fields (channels/sample_rate/block_align/byte_rate mismatch).")
    if not payload[1] or payload[1] % align:
        raise ValueError("Empty or frame-misaligned audio payload.")
    frames = payload[1] // align
    return {
        "encoding": "PCM" if code == 1 else "IEEE_FLOAT",
        "channels": channels,
        "sample_rate": rate,
        "bits_per_sample": bits,
        "frames": frames,
        "duration_seconds": frames / rate,
    }


@dataclass(frozen=True)
class WavBaseline:
    baseline_id: str
    path: Path
    existed: bool
    owner: str | None
    attempt: str | None


def _exists(path: Path) -> bool:
    try:
        path.lstat()
    except FileNotFoundError:
        return False
    return True


def _wav_path_hint(path: Path, action: str) -> str:
    """Actionable refusal for a `path` that is not one .wav file (models often pass the export folder)."""
    if action == "baseline":
        what = ("`path` must be the full .wav file the export will write: the export folder (`directory`) joined "
                "with `file_stem` + '.wav', captured before audio_export_render(action='mixdown_start').")
    else:
        what = ("`path` must be the full path of one .wav file, e.g. the `target_path` returned by "
                "audio_export_render(action='mixdown_start'/'mixdown_poll'), not a folder.")
    found = ""
    try:
        if path.is_dir():
            wavs = sorted((f for f in path.iterdir() if f.suffix.lower() == ".wav" and f.is_file()),
                          key=lambda f: f.stat().st_mtime, reverse=True)[:5]
            found = (f" {str(path)!r} is a folder; .wav files in it (newest first): {[f.name for f in wavs]}." if wavs
                     else f" {str(path)!r} is a folder with no .wav files directly inside it.")
        else:
            found = f" {path.name!r} does not end in .wav."
    except OSError:
        pass
    return f"wav_export_verify(action='{action}') needs a .wav file path.{found} {what}"


def capture_wav_baseline(
    path: str | Path,
    *,
    owner: str | None = None,
    attempt: str | None = None,
) -> WavBaseline:
    """Capture pre-export file absence on a `.wav` destination inside an existing directory."""
    p = Path(path)
    resolved = p.parent.resolve(strict=True) / p.name
    if resolved.suffix.lower() != ".wav":
        raise ValueError(_wav_path_hint(resolved, "baseline"))
    return WavBaseline(
        baseline_id=uuid.uuid4().hex[:16],
        path=resolved,
        existed=_exists(resolved),
        owner=owner,
        attempt=attempt,
    )


def verify_wav_against_baseline(
    baseline: WavBaseline,
    *,
    owner: str | None = None,
    attempt: str | None = None,
    terminal: TerminalSignal = "UNKNOWN",
    measure_loudness: bool = False,
) -> dict[str, Any]:
    """Verify newly created WAV output against its pre-export baseline with strict stability and RIFF checks."""
    if terminal not in ("UNKNOWN", "COMPLETED", "CANCELED", "FAILED"):
        raise ValueError(f"Unrecognized terminal signal: {terminal!r}.")
    match = all(a and b and a == b for a, b in ((baseline.owner, owner), (baseline.attempt, attempt)))
    mismatch = any(a and b and a != b for a, b in ((baseline.owner, owner), (baseline.attempt, attempt)))
    receipt: dict[str, Any] = {
        "baseline_id": baseline.baseline_id,
        "path": str(baseline.path),
        "context": "MISMATCH" if mismatch else "CALLER_MATCHED" if match else "UNKNOWN",
        "owner": owner if match else None,
        "attempt": attempt if match else None,
        "caller_terminal": terminal if match else "UNKNOWN",
        "requested_terminal": terminal,
        **({"terminal_note": "Caller context differs from the baseline." if mismatch else
            "To associate a terminal signal, supply the same nonempty owner and attempt on baseline and verify."}
           if not match and terminal != "UNKNOWN" else {}),
        "host_success_verified": False,
    }
    if baseline.existed:
        return {**receipt, "file": "PREEXISTING_REFUSED"}
    return _read_and_validate_wav(baseline.path, receipt, measure_loudness=measure_loudness)


def inspect_wav_file(path: str | Path, *, measure_loudness: bool = False) -> dict[str, Any]:
    """Point-in-time structural RIFF/WAVE inspection of an existing `.wav` file (no pre-export baseline claim)."""
    p = Path(path)
    resolved = p.parent.resolve(strict=True) / p.name
    picked_from_folder = None
    if resolved.is_dir():
        # Blind r27: a folder was passed. One .wav in it (or one level below) is the obvious file.
        # Blind r33: several -> inspect each (newest first, up to 12) and report per file.
        try:
            found = single_file_in_folder(resolved, (".wav",))
        except ValueError:
            return _inspect_wav_folder(resolved, measure_loudness=measure_loudness)
        if isinstance(found, Path):
            picked_from_folder, resolved = str(resolved), found
    if resolved.suffix.lower() != ".wav":
        raise ValueError(_wav_path_hint(resolved, "inspect"))
    receipt: dict[str, Any] = {
        "path": str(resolved),
        "context": "POINT_IN_TIME_INSPECT",
        "host_success_verified": False,
    }
    if picked_from_folder:
        receipt["picked_from_folder"] = picked_from_folder
    return _read_and_validate_wav(resolved, receipt, measure_loudness=measure_loudness)


_FOLDER_INSPECT_LIMIT = 12


def _inspect_wav_folder(folder: Path, *, measure_loudness: bool = False) -> dict[str, Any]:
    """Point-in-time inspection of every .wav directly in `folder` (or, if none there, one level below)."""
    for pattern in ("*", "*/*"):
        files = sorted((f for f in folder.glob(pattern) if f.is_file() and f.suffix.lower() == ".wav"),
                       key=lambda f: f.stat().st_mtime, reverse=True)
        if files:
            break
    reports = []
    for f in files[:_FOLDER_INSPECT_LIMIT]:
        receipt: dict[str, Any] = {"path": str(f), "context": "POINT_IN_TIME_INSPECT", "host_success_verified": False}
        try:
            reports.append(_read_and_validate_wav(f, receipt, measure_loudness=measure_loudness))
        except (OSError, ValueError) as exc:
            reports.append({**receipt, "file": "UNREADABLE", "error": str(exc)})
    return {"folder": str(folder), "context": "POINT_IN_TIME_INSPECT_FOLDER", "wav_count": len(files),
            "inspected": len(reports), "truncated": len(files) > len(reports), "files": reports,
            "host_success_verified": False}


def single_file_in_folder(folder: Path, suffixes: tuple[str, ...]) -> Path | None:
    """The only file with one of `suffixes` directly in `folder` (or, if none there, one level below); None when there
    is none; raises ValueError listing the candidates when there are several."""
    for depth in (1, 2):
        pattern = "*" if depth == 1 else "*/*"
        files = sorted((f for f in folder.glob(pattern) if f.is_file() and f.suffix.lower() in suffixes),
                       key=lambda f: f.stat().st_mtime, reverse=True)
        if len(files) == 1:
            return files[0]
        if len(files) > 1:
            shown = [str(f.relative_to(folder)) for f in files[:12]]
            raise ValueError(f"{str(folder)!r} is a folder with {len(files)} {'/'.join(suffixes)} files; pass one of them "
                             f"(newest first): {shown}" + (" ..." if len(files) > 12 else ""))
    return None


from contextvars import ContextVar as _ContextVar
# A caller can request just this successful inspection's original bytes. Never
# reread a potentially replaced file when attaching an explicitly requested clip.
_verified_clip = _ContextVar("verified_wav_clip", default=None)


def _read_and_validate_wav(p: Path, receipt: dict[str, Any], *, measure_loudness: bool = False) -> dict[str, Any]:
    try:
        initial = p.lstat()
        if not stat.S_ISREG(initial.st_mode):
            return {**receipt, "file": "NOT_REGULAR"}
        with p.open("rb") as stream:
            opened = os.fstat(stream.fileno())
            if not os.path.samestat(initial, opened):
                return {**receipt, "file": "UNSTABLE"}
            data = stream.read()
            end = os.fstat(stream.fileno())
        final = p.lstat()
    except FileNotFoundError:
        return {**receipt, "file": "ABSENT"}
    except OSError:
        return {**receipt, "file": "UNREADABLE"}

    if (
        not os.path.samestat(opened, final)
        or len({s.st_size for s in (initial, opened, end, final)}) != 1
        or (initial.st_mtime_ns, initial.st_ctime_ns) != (final.st_mtime_ns, final.st_ctime_ns)
        or (opened.st_mtime_ns, opened.st_ctime_ns) != (end.st_mtime_ns, end.st_ctime_ns)
        or len(data) != final.st_size
    ):
        return {**receipt, "file": "UNSTABLE"}
    try:
        info = parse_wav_info(data)
    except ValueError as exc:
        return {**receipt, "file": "INVALID_OR_INCOMPLETE", "detail": str(exc)}
    status_label = "STRUCTURALLY_COMPLETE" if receipt.get("context") == "POINT_IN_TIME_INSPECT" else "NEW_STRUCTURALLY_COMPLETE"
    out: dict[str, Any] = {
        **receipt,
        "file": status_label,
        "sha256": sha256(data).hexdigest(),
        "bytes": len(data),
        **info,
    }
    # Reuse exactly the bytes already verified and hashed. Do not reopen a
    # possibly replaced file or use a sparse preview to judge headroom.
    from ..core.wav_timbre import analyze_wav_timbre, parse_wav_header
    from ..core.wav_levels import export_levels
    header = parse_wav_header(data)
    if header is not None:
        try:
            out.update(export_levels(data, header))
        except (ImportError, ValueError, MemoryError, ArithmeticError):
            out["levels_unavailable"] = True
    if measure_loudness:
        try:
            from ..core.loudness import measure_file
            out["loudness"] = measure_file(p, data=data)
        except Exception as exc:
            out["loudness"] = {"status": "unavailable", "reason": str(exc), "source": "wav_file"}
    if (capture := _verified_clip.get()) is not None:
        capture[:] = [(out["path"], out["sha256"], data)]
    timbre = analyze_wav_timbre(data)
    if timbre is not None:
        out["timbre"] = timbre
    return out


class WavBaselineStore:
    """In-session registry of captured pre-export baselines (never persists across unrelated sessions)."""

    def __init__(self, max_entries: int = 128) -> None:
        self._entries: dict[str, WavBaseline] = {}
        self._max_entries = max_entries
        self._exports = {}

    def capture(self, path: str | Path, *, owner: str | None = None, attempt: str | None = None) -> dict[str, Any]:
        b = capture_wav_baseline(path, owner=owner, attempt=attempt)
        if len(self._entries) >= self._max_entries:
            oldest = next(iter(self._entries))
            del self._entries[oldest]
            self._exports.pop(oldest, None)
        self._entries[b.baseline_id] = b
        return {
            "baseline_id": b.baseline_id,
            "path": str(b.path),
            "existed_before": b.existed,
            "owner": b.owner,
            "attempt": b.attempt,
            "ready_for_new_export": not b.existed,
            "warning": "Destination already exists and will be refused by verify()." if b.existed else None,
        }

    def awaiting(self, path):
        return tuple(key for key, b in self._entries.items() if not b.existed and b.path == path)

    def observe_export(self, keys, target, project_id, out):
        if (out.get("status") != "completed" or out.get("ok") is not True or out.get("verification_issues")
                or not out.get("request_id") or type(out.get("job_id")) is not int
                or not isinstance(out.get("target_path"), str) or Path(out["target_path"]) != target):
            return
        product = out.get("product_at_finish")
        if not isinstance(product, dict) or product.get("readable") is not True:
            return
        digest = product.get("sha256")
        if not isinstance(digest, str) or len(digest) != 64:
            return
        evidence = {"project_id": project_id, "request_id": str(out["request_id"]), "job_id": out["job_id"],
                    "sha256": digest.lower(), "frames": product.get("frames"), "bytes": product.get("bytes"),
                    "channels": product.get("channels"), "sample_rate": product.get("sample_rate"),
                    "bits_per_sample": product.get("bits")}
        for key in keys:
            b = self._entries.get(key)
            if b and not b.existed and b.path == target:
                if key in self._exports and self._exports[key] != evidence:
                    self._exports[key] = None  # multiple receipts for the same path
                else:
                    self._exports[key] = evidence

    def verify(
        self,
        baseline_id: str,
        *,
        owner: str | None = None,
        attempt: str | None = None,
        terminal: TerminalSignal = "UNKNOWN",
        measure_loudness: bool = False,
    ) -> dict[str, Any]:
        b = self._entries.get(baseline_id)
        if b is None:
            raise ValueError(
                f"Unknown baseline_id {baseline_id!r}. Capture a baseline with action='baseline' before exporting."
            )
        result = verify_wav_against_baseline(b, owner=owner, attempt=attempt, terminal=terminal, measure_loudness=measure_loudness)
        if baseline_id not in self._exports:
            return result
        evidence = self._exports[baseline_id]
        if evidence is None:
            result["export_comparison"] = {"match": None, "reason": "multiple_export_receipts_for_path"}
        elif result.get("file") != "NEW_STRUCTURALLY_COMPLETE":
            result["export_comparison"] = {"match": None, "reason": "no_complete_new_wav"}
        else:
            checked = [k for k in ("sha256", "frames", "bytes", "channels", "sample_rate", "bits_per_sample")
                       if evidence.get(k) is not None and result.get(k) is not None]
            differences = [k for k in checked if result[k] != evidence[k]]
            result["export_comparison"] = {
                "basis": "same_session_product_at_finish", "match": not differences if "sha256" in checked else None,
                "checked": checked, "differences": differences, **evidence}
        return result
