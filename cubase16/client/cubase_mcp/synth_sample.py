"""External source and dependency handling for Serum 2. Editor operations never relocate user samples."""

from pathlib import Path
import math
import re
import struct
import os
from .synth_codec import sha, fresh
from . import synth_tone as tone


def info(p):
    p = Path(p)
    with p.open("rb") as f:
        header = f.read(12)
        if header[:4] == b"fLaC" and header[4] & 127 == 0:
            f.seek(18)
            data = int.from_bytes(f.read(8), "big")
            sr = data >> 44
            channels = ((data >> 41) & 7) + 1
            frames = data & ((1 << 36) - 1)
        elif header[:4] == b"RIFF" and header[8:12] == b"WAVE":
            fmt = None
            size = None
            end = os.fstat(f.fileno()).st_size
            while f.tell() + 8 <= end:
                label, n = struct.unpack("<4sI", f.read(8))
                pos = f.tell()
                if pos + n > end:
                    raise ValueError(f"Truncated WAV data in {p.name}")
                if label == b"fmt " and n >= 16:
                    fmt = struct.unpack("<HHIIHH", f.read(16))
                elif label == b"data":
                    size = n
                if fmt and size:
                    break
                f.seek(pos + n + n % 2)
            if not fmt or not size or not fmt[4] or size % fmt[4] or fmt[0] not in (1, 3, 65534):
                raise ValueError("Expected PCM/float WAV or FLAC with known frame count")
            _, channels, sr, _, block, _ = fmt
            frames = size // block
        else:
            raise ValueError("Use a WAV or FLAC file, or load via Serum's browser first")
        if channels == 0 or sr == 0 or not frames:
            raise ValueError("Cannot determine waveform size")
        return dict(numChannels=channels, sampleRate=sr, numFrames=frames)


def make_map(j):
    if not j.get("output") or Path(j["output"]).suffix.lower() != ".sfz":
        raise ValueError("map creates an SFZ file. Use output='Keys.sfz', zones=[{'path':'note.wav','root':60}]. For a synth preset use edit.")
    path = Path(j["output"]).resolve()
    rows = j.get("zones", j.get("samples"))
    if "zones" in j and "samples" in j and j["zones"] != j["samples"]:
        raise ValueError("Use zones or samples for one list of keyboard regions.")
    if rows is None and (j.get("path") or j.get("sample")):
        rows = [{k:v for k,v in j.items() if k in ("path","sample","root","root_key","pitch_keycenter","lokey","hikey","key","lovel","hivel","tune","transpose","volume","pan","offset","end","loop_start","loop_end","seq_length","seq_position")}]
    if isinstance(rows, dict):
        rows = [rows]
    if not isinstance(rows,list) or not rows:
        raise ValueError("Use zones=[{'path':'note.wav','pitch_keycenter':60,'lokey':48,'hikey':72}] with a new .sfz output.")
    lines = []
    for n, region_input in enumerate(rows):
        try:
            if not isinstance(region_input,dict):
                raise ValueError("Expected a region object with a WAV or FLAC path.")
            row = dict(region_input)
            for alias, proper in (("sample","path"),("root","pitch_keycenter"),("root_key","pitch_keycenter")):
                if alias not in row:
                    continue
                value = row.pop(alias)
                if proper in row and row[proper] != value and not (
                        proper=="path" and Path(row[proper]).resolve() == Path(value).resolve()):
                    raise ValueError(f"{alias} and {proper} disagree.")
                row.setdefault(proper,value)
            if not row.get("path"):
                raise ValueError("Use path or sample for the zone audio file.")
            p = Path(row["path"]).resolve()
            info(p)
            try:
                key = os.path.relpath(p, path.parent).replace("\\", "/")
            except ValueError:
                key = p.as_posix()
            region = []
            for tag in (
                "lokey",
                "hikey",
                "pitch_keycenter",
                "lovel",
                "hivel",
                "key",
                "tune",
                "transpose",
                "volume",
                "pan",
                "offset",
                "end",
                "loop_start",
                "loop_end",
                "seq_length",
                "seq_position",
            ):
                if tag in row:
                    v = row[tag]
                    if not isinstance(v, (int, float)) or isinstance(v, bool) or not math.isfinite(v):
                        raise ValueError(f"Use an SFZ number for {tag}")
                    region.append(f"{tag}={v}")
            extra = set(row) - {"path"} - {k.split("=")[0] for k in region}
            if extra:
                raise ValueError(f"Unknown region keys {sorted(extra)}. Use path, root, lokey, hikey, lovel, hivel, key, pitch_keycenter or supported SFZ controls. For custom opcodes use an existing SFZ.")
            lines.append("<region> " + " ".join(region) + f" sample={key}")
        except (OSError, ValueError, TypeError, KeyError) as exc:
            raise ValueError(f"zone[{n}]: {exc}") from exc
    if not lines:
        raise ValueError("Provide one or more zones")
    data = ("\n".join(lines) + "\n").encode("utf8")
    return dict(status="saved", output=fresh(path, data), sha256=sha(data), zones=len(lines))


def multi(path):
    text = path.read_text(encoding="utf-8-sig")
    # Ignore line comments and keep spaces in paths. Preserve all opcodes
    # verbatim in the embedded document. No expansion of macros or includes.
    clean = re.sub(r"(?m)(^|[ \t])//[^\n]*", " ", text)
    if re.search(r"(?m)^\s*#(?:include|define)\b", clean):
        raise ValueError("Resolve SFZ includes or macros first, or load the SFZ in Serum")
    files = {}
    base = path.parent
    for token in re.finditer(
        r"(?im)(?<!\S)(sample|default_path)\s*=\s*(.+?)(?=\s+[a-z_0-9]+\s*=|\s*<|$)", clean
    ):
        item = token[2].strip().strip('"')
        if token[1].lower() == "default_path":
            base = (path.parent / item).resolve()
            continue
        if item.startswith("*"):
            continue
        p = (base / item).resolve()
        try:
            key = os.path.relpath(p, path.parent)
        except ValueError:
            key = str(p)
        files[key] = info(p)
    if not files:
        raise ValueError("No sample= WAV/FLAC regions found in SFZ")
    return dict(sfzPath=str(path), embedded_sfz=text, files=files)


def drop_assets(parent, idx, keep):
    removed = []
    for name in ("WT", "Sample", "MultiSample", "Granular", "Spectral"):
        k = f"{name}Osc{idx}"
        mod = parent.get(k)
        if not mod or name == keep:
            continue
        for key in (
            "samplePath",
            "samplePathRelative",
            "sfzPath",
            "sfzPathRelative",
            "files",
            "embedded_sfz",
            "numChannels",
            "numFrames",
            "sampleRate",
            "baseNote",
            "baseDetune",
            "gain",
            "trimHead",
            "trimTail",
            "edgeFadeMs",
            "relativePathToWT",
            "embeddedWTData",
            "storedPhasePos",
            "tableDisplayName",
            "interpolateAfterLoad",
        ):
            if key in mod:
                removed.append(k + "." + key)
                del mod[key]
        # Serum retires the previous wavetable position with its table.
        # Leave all other oscillator and modulation fields intact.
        params = mod.get("plainParams")
        if name == "WT" and isinstance(params, dict) and "kParamTablePos" in params:
            removed.append(k + ".kParamTablePos")
            del params["kParamTablePos"]
            if not params:
                mod["plainParams"] = "default"
    return removed


def bind(o, e, setparams):
    kind = tone.key(e.get("kind", "sample"))
    if kind in ("noise", "sub"):
        idx = 3 if kind == "noise" else 4
        if "target" in e and tone.key(e["target"]) != kind:
            raise ValueError("Noise and Sub are individual sources")
        name = kind.title()
        tag = None
    else:
        target = tone.key(e.get("target", "Osc A")).removeprefix("osc")
        idx = {"a": 0, "b": 1, "c": 2, "1": 0, "2": 1, "3": 2}[target]
        if kind == "wt":
            kind = "wavetable"
        tag = tone.mapped(tone.TYPES, kind)
        name = tone.TYPES[tag]
    osc = o[f"Oscillator{idx}"]
    module = ("WT" if name == "Wavetable" else name) + "Osc"
    body = osc[module + str(idx)]
    p = dict(e.get("params", {}))
    m = dict(e.get("source_params", {}))
    report = dict(target=tone.SLOTS[idx], kind=name)
    if idx < 3:
        report["retired"] = drop_assets(osc, idx, "WT" if name == "Wavetable" else name)
        p["Type"] = tag
    if "path" in e:
        f = Path(e["path"]).resolve()
        if name in ("Sub", "Wavetable"):
            raise ValueError("Use wave for wavetable imports. Sub has built-in shapes.")
        for key in (
            "samplePath",
            "samplePathRelative",
            "sfzPath",
            "sfzPathRelative",
            "sfzName",
            "relativePathToNoiseSample",
            "pathToNoiseSample",
            "numChannels",
            "numFrames",
            "sampleRate",
            "baseNote",
            "baseDetune",
            "gain",
            "trimHead",
            "trimTail",
            "edgeFadeMs",
        ):
            body.pop(key, None)
        if name == "MultiSample":
            body.update(multi(f))
            report["files"] = len(body["files"])
        else:
            meta = info(f)
            body.update(meta)
            report.update(meta)
            body["pathToNoiseSample" if idx == 3 else "samplePath"] = str(f)
        report.update(path=str(f), embedded_audio=False)
    if idx == 4 and "shape" in e:
        m["Shape"] = tone.mapped(tone.SHAPES, e["shape"])
    if idx == 3 and "one_shot" in e:
        m["OneShot"] = 1 if tone.flag(e["one_shot"]) else None
    if "voices" in e:
        p["Unison"] = None if e["voices"] == 1 else e["voices"]
    tone.oscillator(e, idx, p)
    setparams(osc, p, "Oscillator")
    if m:
        setparams(body, m, module)
    return report


def descriptor(row):
    d = {
        key: row[key]
        for key in (
            "numChannels",
            "numFrames",
            "sampleRate",
            "trimHead",
            "trimTail",
            "gain",
            "edgeFadeMs",
            "baseNote",
            "baseDetune",
            "samplePath",
            "samplePathRelative",
            "sfzPath",
            "sfzPathRelative",
            "pathToNoiseSample",
            "relativePathToNoiseSample",
        )
        if row.get(key) is not None and row[key] != ""
    }
    if row.get("embedded_sfz"):
        text = row["embedded_sfz"]
        d["map_sha256"] = sha(text.replace("\r\n", "\n").encode("utf8"))
        d["regions"] = len(re.findall(r"(?i)<region>", text))
    if row.get("files"):
        d["files"] = {k.replace("\\", "/"): v for k, v in row["files"].items()}
    return d


def audit(o, roots):
    """I/O only by request. No searching or silent relinking. Do not touch network paths."""
    rows = []

    def check(p, keys):
        src = str(p)
        row = dict(address=keys, path=src)
        rows.append(row)
        if not src or src.startswith(("\\\\", "//")):
            row["status"] = "unresolved"
            return
        path = Path(src)
        if not path.is_absolute():
            row["status"] = "needs_root"
            return
        try:
            row["status"] = "found" if path.is_file() else "missing"
            if row["status"] == "found":
                row["bytes"] = path.stat().st_size
        except OSError:
            row["status"] = "unreadable"

    folder = {
        "relativePathToNoiseSample": "noise",
        "samplePathRelative": "samples",
        "relativePathToWT": "tables",
        "sfzPathRelative": "sfz",
    }
    for key, v in o.items():
        if not key.startswith("Oscillator") or not isinstance(v, dict):
            continue
        for name, body in v.items():
            if not isinstance(body, dict) or name == "plainParams":
                continue
            sfz = None
            for k in (*folder, "samplePath", "pathToNoiseSample", "sfzPath"):
                if not body.get(k):
                    continue
                p = Path(body[k])
                if k in folder and roots.get(folder[k]):
                    p = Path(roots[folder[k]]) / p
                if k.startswith("sfzPath"):
                    sfz = p
                check(p, [key, name, k])
            for file in body.get("files", {}):
                check(sfz.parent / file if sfz else file, [key, name, "files", file])
    return dict(
        files=rows,
        resolved=all(x.get("status") == "found" for x in rows),
        scope="Serum oscillator resources only, not FX impulse responses",
    )
