"""Measurements from an already exported WAV. No Cubase calls or changes to the audio."""
from __future__ import annotations

from contextlib import nullcontext
from math import log10
from pathlib import Path


def _db(level):
    return round(20 * log10(level), 3) if level > 0 else None


def _unit(block, code, width, np):
    if code == 3:
        samples = np.frombuffer(block, dtype="<f" + str(width))
        if not np.isfinite(samples).all():
            raise ValueError("non-finite WAV sample")
        return samples.astype(np.float64, copy=False)
    if width == 1:
        return (np.frombuffer(block, dtype=np.uint8).astype(np.float64) - 128) / 128
    if width == 3:
        b = np.frombuffer(block, dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        data = (b[:, 0] << 8) | (b[:, 1] << 16) | (b[:, 2] << 24)
        return data.astype(np.float64) / 2147483648
    return np.frombuffer(block, dtype="<i" + str(width)).astype(np.float64) / (1 << (8 * width - 1))


def export_levels(path: Path | bytes, hdr: dict) -> dict:
    """Peak for short prints or an explicit in-memory WAV check. Large exports read only their tail.

    Work in bounded chunks. The RMS covers every interleaved sample, including channels that would cancel
    in a mono downmix. The optional result is separate from the export receipt and sampled timbre.
    """
    import numpy as np
    frames, rate = hdr["frames"], hdr["sample_rate"]
    tail = min(frames, max(1, round(rate / 4)))
    data = memoryview(path) if isinstance(path, bytes) else None
    whole = data is not None or (frames <= 30 * rate and hdr["data_bytes"] <= 64 * 1024 * 1024)
    first = 0 if whole else frames - tail
    size, width = hdr["align"], hdr["bits_per_sample"] // 8
    energy = peak = 0.0
    if not frames or not size or size != hdr["channels"] * width:
        return {}
    with (nullcontext(None) if data is not None else path.open("rb")) as f:
        if f is not None:
            f.seek(hdr["data_offset"] + first * size)
        while first < frames:
            n = min(frames - first, max(1, (256 * 1024) // size))
            pos = hdr["data_offset"] + first * size
            raw = data[pos:pos+n*size] if data is not None else f.read(n * size)
            if len(raw) != n * size:
                return {}
            values = _unit(raw, hdr["code"], width, np)
            if whole:
                peak = max(peak, float(np.max(np.abs(values))))
            if first + n > frames - tail:
                # The tail can span multiple chunks. Never shadow the source
                # buffer (or the file-backed sentinel) with the tail samples.
                tail_values = values[max(0, frames - tail - first) * hdr["channels"]:]
                energy += float(np.sum(tail_values * tail_values))
            first += n
    result = {"tail_frames": tail, "tail_seconds": round(tail / rate, 6),
              "tail_rms_dbfs": _db((energy / (tail * hdr["channels"])) ** .5)}
    if whole:
        result.update(sample_peak_dbfs=_db(peak), peak_frames=frames,
                      peak_scope="all_samples_all_channels")
    return result
