"""Optional Windows preview clip. No edits to source files or system gain."""
from pathlib import Path
from math import isfinite
import wave
from .wav_timbre import parse_wav_header

def describe(path):
    if not path:
        return {}
    hdr = parse_wav_header(Path(path))
    if not hdr:
        return {}
    return {k: hdr[k] for k in ("duration_seconds", "sample_rate", "channels", "bits_per_sample")}

def _decode(raw, code, bits):
    import numpy as np
    if code == 3:
        values = np.frombuffer(raw, "<f4" if bits == 32 else "<f8").astype(np.float64)
        return np.nan_to_num(values, nan=0, posinf=0, neginf=0, copy=False)
    if bits == 8:
        return (np.frombuffer(raw, np.uint8).astype(np.float64) - 128) / 128
    if bits == 24:
        b = np.frombuffer(raw, np.uint8).reshape(-1, 3).astype(np.int32)
        return ((b[:,0] << 8) | (b[:,1] << 16) | (b[:,2] << 24)) / 2147483648.
    return np.frombuffer(raw, "<i2" if bits == 16 else "<i4").astype(np.float64) / (1 << (bits-1))

def render_clip(path, temp, start, duration, gain_db):
    """Stream only the explicit window, in source channels and sample rate."""
    import numpy as np
    import io
    memory = isinstance(path, bytes)
    hdr = parse_wav_header(path if memory else Path(path))
    if not hdr:
        raise ValueError("Clip preview needs a PCM or floating-point WAV. Omit clip options to play the source directly.")
    if not isfinite(start) or start < 0 or (duration is not None and (not isfinite(duration) or duration <= 0)):
        raise ValueError("Use a nonnegative start_seconds and a positive duration_seconds.")
    if not isfinite(gain_db):
        raise ValueError("gain_db must be finite.")
    try:
        gain = 10.0 ** (gain_db/20.0)
    except OverflowError as exc:
        raise ValueError("gain_db exceeds the numeric range for preview.") from exc
    rate, channels, align = hdr["sample_rate"], hdr["channels"], hdr["align"]
    full = hdr["frames"]
    if start >= full / rate:
        raise ValueError(f"Preview starts beyond this WAV ({full/rate:g} s).")
    first = round(start*rate)
    count = full - first
    if duration is not None and duration < count / rate:
        count = round(duration*rate)
    if count <= 0:
        raise ValueError("The requested preview has no audio frames at this sample rate.")
    if count * channels * 2 + 36 > 0xffffffff:
        raise ValueError("The Windows preview WAV would exceed 4 GB. Select a shorter duration_seconds.")
    # Only soften cuts inside the source. Preserve natural transients at the original edges.
    ramp = min(round(0.003 * rate), count // 2)
    clipped = 0
    source = io.BytesIO(path) if memory else Path(path).open("rb")
    with source as fh, wave.open(temp if isinstance(temp, io.BytesIO) else str(temp), "wb") as out:
        fh.seek(hdr["data_offset"] + first*align)
        out.setparams((channels, 2, rate, count, "NONE", "not compressed"))
        step = max(1, 262144 // align)
        for i in range(0, count, step):
            size = min(count-i, step)
            raw = fh.read(size*align)
            if len(raw) != size*align:
                raise ValueError("WAV changed while preparing the clip. Search again.")
            samples = _decode(raw, hdr["code"], hdr["bits_per_sample"]).reshape(-1, channels)
            with np.errstate(over="ignore"):
                samples *= gain
            if ramp and first and i < ramp:
                n = min(size, ramp-i)
                samples[:n] *= (np.arange(i+1,i+n+1)/ramp)[:,None]
            if ramp and first+count < full and i+size > count-ramp:
                n = min(size, i+size-count+ramp)
                samples[-n:] *= (np.arange(count-i-size+n,count-i-size,-1)/ramp)[:,None]
            clipped += int(np.count_nonzero(np.abs(samples) > 1.0))
            out.writeframesraw(np.clip(np.rint(np.clip(samples,-1,1)*32768), -32768, 32767).astype("<i2").tobytes())
    return {"start_seconds": first/rate, "duration_seconds": count/rate, "source_duration_seconds": full/rate,
            "gain_db": gain_db, "sample_rate": rate, "channels": channels, "preview_frames": count,
            "clipped_samples": clipped, "edge_ramp_frames": ramp if first or first+count < full else 0}
