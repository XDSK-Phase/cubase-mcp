"""Frame-level PCM/float WAV support for wavetable oscillators."""

import math, struct, wave, array
from pathlib import Path
from .synth_codec import sha, fresh


def samples(path, frame=1):
    b = Path(path).read_bytes()
    if b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        raise ValueError("Expected a RIFF WAV table")
    i = 12
    chunks = {}
    while i + 8 <= len(b):
        tag, n = struct.unpack_from("<4sI", b, i)
        i += 8
        if i + n > len(b):
            raise ValueError("Truncated WAV")
        chunks[tag] = memoryview(b)[i : i + n]
        i += n + (n % 2)
    fmt = chunks[b"fmt "]
    data = chunks[b"data"]
    kind, ch, sr, _, block, bits = struct.unpack_from("<HHIIHH", fmt)
    if kind == 65534:
        kind = struct.unpack_from("<H", fmt, 24)[0]
    if (
        not ch
        or not sr
        or not bits
        or type(frame) is not int
        or frame < 1
        or bits % 8
        or ch * (bits // 8) != block
    ):
        raise ValueError("Invalid WAV geometry")
    if len(data) % (frame * block) or not data:
        raise ValueError(f"WAV has {len(data)//block} samples per channel. A wavetable needs complete frames of {frame}. Set frame_samples to the source's actual frame size. For ordinary audio use preview_mode='sample' with action='preview'.")
    if kind == 3 and bits in (32, 64):
        vals = [x[0] for x in struct.iter_unpack("<f" if bits == 32 else "<d", data)]
    elif kind == 1 and bits in (8, 16, 24, 32):
        step = bits // 8
        vals = [
            (int.from_bytes(data[i : i + step], "little", signed=bits > 8) - (128 if bits == 8 else 0))
            / 2 ** (bits - 1)
            for i in range(0, len(data), step)
        ]
    else:
        raise ValueError("Use PCM or floating-point WAV")
    if not all(map(math.isfinite, vals)):
        raise ValueError("Non-finite sample")
    return vals, dict(wav=str(Path(path).resolve()), sha256=sha(b), source_rate=sr, channels=ch)


def read(path, frame=2048, channel="mix"):
    vals, meta = samples(path, frame)
    ch = meta["channels"]
    if channel == "mix":
        mono = [sum(vals[i : i + ch]) / ch for i in range(0, len(vals), ch)]
    else:
        if not 1 <= int(channel) <= ch:
            raise ValueError("channel is 1-based or mix")
        mono = vals[int(channel) - 1 :: ch]
    if frame != 2048:

        def interp(j, u):
            k = int(u)
            f = u - k
            return mono[j + k] * (1 - f) + mono[j + (k + 1) % frame] * f

        mono = [interp(j, k * frame / 2048) for j in range(0, len(mono), frame) for k in range(2048)]
    return mono, dict(
        **meta,
        frames=len(mono) // 2048,
        channel=channel,
        frame_samples=frame,
    )


def search(roots, query, offset=0, limit=None):
    found = []
    for r in roots:
        r = Path(r)
        if not r.is_dir():
            raise FileNotFoundError(r)
        for p in r.rglob("*.wav"):
            if query.casefold() in str(p.relative_to(r)).casefold():
                found.append(
                    dict(
                        name=p.stem,
                        path=str(p.resolve()),
                        relative=str(p.relative_to(r).as_posix()),
                        bytes=p.stat().st_size,
                    )
                )
    found.sort(key=lambda t: t["path"].casefold())
    return dict(
        status="ok", total=len(found), tables=found[offset : None if limit is None else offset + limit]
    )


def sample_preview(path,out,seconds=2,channel=None):
    """Audition a sample at its native rate. Do not loop or infer oscillator frames."""
    import io
    if type(seconds) not in (int,float) or not math.isfinite(seconds) or seconds<=0:
        raise ValueError("Use a positive duration in seconds.")
    vals,info=samples(path)
    rate,ch=info["source_rate"],info["channels"]
    count=min(len(vals)//ch,max(1,round(rate*seconds)))
    data=vals[:count*ch]
    if channel=="mix":
        data=[sum(data[i:i+ch])/ch for i in range(0,len(data),ch)]
        ch=1
    elif channel is not None:
        if type(channel) is not int or not 1<=channel<=ch:
            raise ValueError("Omit channel to keep all channels, or use a 1-based channel number or mix.")
        data=data[channel-1::ch]
        ch=1
    pcm=array.array("h",(min(32767,max(-32768,round(s*32768))) for s in data))
    stream=io.BytesIO()
    with wave.open(stream,"wb") as f:
        f.setparams((ch,2,rate,count,"NONE","pcm"))
        f.writeframes(pcm.tobytes())
    return dict(status="ok",preview="audio_sample",path=fresh(out,stream.getvalue()),source=info,
                channels=ch,frames=count,seconds=count/rate,bit_depth=16)


def preview(path, out, hz=220, seconds=2, **kw):
    import io

    samples, info = read(path, **kw)
    if hz <= 0 or seconds <= 0:
        raise ValueError("Positive Hz and seconds required")
    rate = 44100
    length = round(seconds * rate)
    outpcm = array.array("h")
    for i in range(length):
        u = i * hz * 2048 / rate % 2048
        k = int(u)
        v = i / max(1, length - 1) * (info["frames"] - 1)
        j = int(v)

        def interp(j):
            return (1 - u + k) * samples[j * 2048 + k] + (u - k) * samples[j * 2048 + (k + 1) % 2048]

        val = interp(j) * (1 - v + j) + interp(min(info["frames"] - 1, j + 1)) * (v - j)
        outpcm.append(round(max(-1.0, min(1.0, val)) * 7500 * min(1, i / 220, (length - 1 - i) / 220)))
    stream = io.BytesIO()
    with wave.open(stream, "wb") as f:
        f.setparams((1, 2, rate, length, "NONE", "pcm"))
        f.writeframes(outpcm.tobytes())
    return dict(
        status="ok", preview="raw_wavetable_scan", hz=hz, path=fresh(out, stream.getvalue()), source=info
    )
