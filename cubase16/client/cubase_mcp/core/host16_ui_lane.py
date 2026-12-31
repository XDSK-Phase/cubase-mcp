"""Questions of Cubase 16 whose text and buttons are drawn, and requests that wait for one.

Live, 2026-12-23: the moved-folder question of 16.0.5 is a SteinbergWindowClass window with no child of class Button. The
bridge's `ui_windows` reply then says `"drawn_controls": "client"`: the window is captured (no focus, no z-order change), read with
the OCR engine of Windows, and the drawn buttons enter the row as `buttons` with a handle of their own (`<window>.b<n>`). Every
flow of adapters/ui_ops.py then works unchanged. A press on such a handle becomes a click that the bridge posts only while the
pixels of that button are still the ones that were read.

The 15 bridge never sends `drawn_controls` nor `interim`, so nothing here runs with it.
"""
from __future__ import annotations

from contextlib import suppress
from difflib import SequenceMatcher
from functools import lru_cache
import hashlib
import json
from operator import mul
import os
from pathlib import Path
import re
import tempfile
from time import monotonic, sleep
import unicodedata

from .mailbox import BridgeError

_SEEN: dict[tuple[str, str], dict] = {}    # (mailbox, window) -> the last reading
_WAITING: dict[str, int] = {}              # mailbox -> the request that waits for an answer
_FRESH = 5.0                               # seconds before an unchanged window is compared with its picture again
_CHANGED = ("drawn_target_changed_since_it_was_read", "window_changed_since_it_was_read")


# ---- reading ------------------------------------------------------------------------------------------

def _words(pictures: list[Path], lang: str) -> list[list[list[dict]]] | None:
    """Reuse 15's OCR worker. A language fallback is allowed only if that language is unavailable."""
    from ..adapters import win_ocr
    got = []
    try:
        for path in pictures:
            lines = win_ocr.grouped_words(path, lang)
            if lines is None:
                return None
            got.append([[{"t": w["s"], **{k: w[k] for k in "xywh"}} for w in line] for line in lines])
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise BridgeError(f"Windows OCR gave no usable word boundaries ({type(exc).__name__})") from exc
    return got


def _join(words: list[dict]) -> str:
    """Chinese words follow each other without a space, others keep one."""
    out = ""
    for w in words:
        t = str(w["t"])
        if out and out[-1].isascii() and t[:1].isascii() and out[-1] not in "([" and t[0] not in ")].,?!:;":
            out += " "
        out += t
    return out


def _segments(lines: list[list[dict]]) -> list[dict]:
    """Runs of words that belong together: the same line, no gap wider than about one character height."""
    out = []
    for words in lines:
        run: list[dict] = []
        for w in sorted(words, key=lambda w: w["x"]) + [None]:
            if run and (w is None or w["x"] - (run[-1]["x"] + run[-1]["w"]) > 1.1 * max(run[-1]["h"], w["h"])):
                x, y = run[0]["x"], min(v["y"] for v in run)
                out.append({"text": _join(run), "x": x, "y": y, "r": max(v["x"] + v["w"] for v in run),
                            "b": max(v["y"] + v["h"] for v in run)})
                run = []
            if w is not None:
                run.append(w)
    return out


# Seen with the Chinese engine on small interface text: a character taken apart, or its near twin.
_MISREAD = (("亻呆", "保"), ("俣", "保"), ("亻尉寺", "保持"), ("亻牛", "件"), ("亻寺", "待"), ("忖", "过"), ("讠人", "认"), ("取冫肖", "取消"), ("疋", "是"), ("冫肖", "消"))


def _repair(text: str) -> str:
    for wrong, right in _MISREAD:
        text = text.replace(wrong, right)
    return text


def _fold(text: str) -> str:
    """A label as compared: width, case, spaces, brackets and quotes ignored; the usual misreadings of small text undone."""
    t = re.sub(r"[\s()\[\]{}〔〕冫&.,。、·:;'\"‘’“”_|\-]", "", _repair(unicodedata.normalize("NFKC", text or "").casefold()))
    t = re.sub(r"^[1il!]?日(?=[2z]?$)", "旧", t)
    t = re.sub(r"^旧[2z]$", "旧2", t)
    t = re.sub(r"^(新建|new)[1il!]$", r"\g<1>1", t)
    return {"0k": "ok", "cance": "cancel", "cance丨": "cancel", "donttsave": "dontsave"}.get(t, t)


def _known() -> dict[str, str]:
    from ..adapters.ui_ops import DIALOG_RULES
    labels = {name for rule in DIALOG_RULES.values() for group in rule["buttons"] for name in group}
    return {_fold(name): "OK" if name == "ok" else name for name in sorted(labels)}


_CHECKBOX = ("今后不再询问", "不再询问", "不再显示", "don'taskagain", "donotaskagain", "don'tshow", "donotshow")


def _is_checkbox(text: str) -> bool:
    t = re.sub(r"\s+", "", text.casefold().replace("’", "'"))
    return any(c in t for c in _CHECKBOX)


def layout(lines: list[list[dict]], height: float, title: str = "") -> tuple[str, list[dict]]:
    """(message text, drawn buttons). Buttons are the lowest row of short texts, plus any line that is exactly a known label."""
    known, segments = _known(), _segments(lines)
    segments = [s for s in segments if not (s["b"] < height * .22 and title and _fold(s["text"]) == _fold(title))]
    usable = [s for s in segments if s["text"].strip() and not _is_checkbox(s["text"])]
    if not usable:
        return " ".join(s["text"] for s in segments), []
    low = max(usable, key=lambda s: s["y"] + s["b"])
    middle, size = (low["y"] + low["b"]) / 2, low["b"] - low["y"]
    row = [s for s in usable if abs((s["y"] + s["b"]) / 2 - middle) <= .7 * size]
    # A message without a readable button ends in a sentence, not in a button.
    short = all(len(_fold(s["text"])) <= 24 and not re.search(r"[。？！?!]$", s["text"].strip()) for s in row)
    if low["b"] < height * .5 or not short:
        row = []
    buttons = row + [s for s in usable if s not in row and _fold(s["text"]) in known]
    buttons.sort(key=lambda s: (round(s["y"] / max(1.0, 2 * size)), s["x"]))
    body = "\n".join(s["text"] for s in segments if s not in buttons)
    return body, [dict(s, text=known.get(_fold(s["text"]), s["text"].strip())) for s in buttons]


def _runs(flags, gap: int) -> list[tuple[int, int]]:
    """[start, end) of the true stretches; stretches closer than `gap` are one."""
    out: list[list[int]] = []
    for i, on in enumerate(flags):
        if on:
            if out and i - out[-1][1] < gap:
                out[-1][1] = i + 1
            else:
                out.append([i, i + 1])
    return [(a, b) for a, b in out]


def _mode(image) -> tuple:
    return max(image.getcolors(image.width * image.height), key=lambda c: c[0])[1]


def _ink(image, ground, least: int = 14) -> list[bytes]:
    """Per row one byte per pixel: not 0 where the picture differs from the ground colour."""
    from PIL import Image, ImageChops
    diff = ImageChops.difference(image, Image.new("RGB", image.size, ground)).split()
    one = ImageChops.lighter(ImageChops.lighter(diff[0], diff[1]), diff[2]).point([0] * least + [255] * (256 - least))
    raw, w = one.tobytes(), image.width
    return [raw[y * w:(y + 1) * w] for y in range(image.height)]


def _inside(rows: list[bytes], part: float) -> tuple[int, int]:
    """Columns to leave out at the left and the right: up to the last one that is ink along `part` of the height. A captured window of
    16 has a black strip of 11 pixels at three edges, and its message stands in an outlined panel (live pictures of 2026-12-24)."""
    w = len(rows[0]) if rows else 0
    solid = [x for x in (*range(w // 10), *range(w - w // 10, w)) if len(rows) - sum(r[x] == 0 for r in rows) >= part * len(rows)]
    return max((x + 1 for x in solid if x < w // 2), default=0), max((w - x for x in solid if x >= w // 2), default=0)


def boxes(image) -> tuple[list[tuple[int, int, int, int]], int]:
    """(drawn buttons, upper edge of their row) of a message window, from its pixels alone: faces or outlines on a common ground."""
    w, h = image.size
    x0, y0 = 4, int(h * .4)
    part = image.crop((x0, y0, w - 4, h - 4))
    ground = _mode(part.crop((0, part.height // 2, part.width, part.height)))
    rows = _ink(part, ground)
    left, right = _inside(rows, .95)
    if left or right:
        x0 += left
        part = part.crop((left, 0, part.width - right, part.height))
        rows = _ink(part, ground)
    found: list[tuple[int, int, int, int]] = []
    size = 0
    for top, bottom in reversed(_runs([any(r) and r.count(0) > .03 * len(r) for r in rows], 2)):
        tall = bottom - top
        if not 16 <= tall <= 120:
            if found:
                break
            continue
        # a face (or an outline) has a nearly unbroken edge; a line of text has none
        columns = _runs([any(r[x] for r in rows[top:bottom]) for x in range(part.width)], 3)
        edge = [bytes(max(r[x] for r in rows[top:top + 4]) for x in range(part.width))]
        faces = [(a, b) for a, b in columns if b - a >= 1.2 * tall and sum(map(bool, edge[0][a:b])) >= .75 * (b - a) and b - a < .9 * part.width]
        if not faces or (size and abs(tall - size) > .25 * size):
            if found:
                break
            continue
        size = tall
        found = [(x0 + a, y0 + top, x0 + b, y0 + bottom) for a, b in faces] + found
    return found, (min(b[1] for b in found) if found else h)


def marks(image, edge: int) -> list[dict]:
    """Radio buttons above the row of buttons: round marks in one column, each with something written right of it. One alone is none.
    `selected`: the mark that differs from all others (None when that is not clear)."""
    top = int(image.height * .12)
    part = image.crop((4, top, image.width - 4, max(top + 1, edge)))
    ground, found = _mode(part), []
    rows = _ink(part, ground, 14)
    left, right = _inside(rows, .8)
    at = 4 + left
    part = part.crop((left, 0, part.width - right, part.height))
    rows = _ink(part, ground, 40)
    for a, b in _runs([any(r) for r in rows], 2):
        if not 8 <= b - a <= 48:
            continue
        columns = _runs([any(r[x] for r in rows[a:b]) for x in range(part.width)], 4)
        if len(columns) < 2:
            continue
        l, r = columns[0]
        ys = [y for y in range(a, b) if any(rows[y][l:r])]
        t, d = ys[0], ys[-1] + 1
        wide, tall = r - l, d - t
        if not (8 <= wide <= 30 and abs(wide - tall) <= max(2, .15 * wide)) or columns[1][0] - r > 3 * wide:
            continue
        if any(rows[y][x] for y in (t, d - 1) for x in (l, r - 1)):        # a square: a checkbox, or a character
            continue
        found.append({"x": at + l, "y": top + t, "r": at + r, "b": top + d, "end": at + columns[-1][1],
                      "ink": sum(bool(rows[y][x]) for y in range(t, d) for x in range(l, r)) / (wide * tall),
                      "look": [part.getpixel((l + wide * i // 12, t + tall * j // 12)) for j in range(12) for i in range(12)]})
    column = [m for m in found if sum(abs(m["x"] - o["x"]) <= 2 for o in found) >= 2]
    apart = [[sum(max(abs(a - b) for a, b in zip(p, q)) > 40 for p, q in zip(m["look"], o["look"])) for o in column if o is not m]
             for m in column]                                                # by colour: filled discs differ in nothing else
    odd = [n for n, d in enumerate(apart) if d and min(d) > 8]
    if len(column) == 2 and len(odd) == 2:                                   # of two, the one with clearly more in it, else unknown
        less, more = sorted(odd, key=lambda n: column[n]["ink"])
        odd = [more] if column[more]["ink"] - column[less]["ink"] > .05 else []
    for n, m in enumerate(column):
        m["selected"] = n == odd[0] if len(odd) == 1 else None
    return column


def _choices(image, edge: int, segments: list[dict]) -> list[dict]:
    out = []
    for n, m in enumerate(marks(image, edge)):
        middle = (m["y"] + m["b"]) / 2
        text = " ".join(s["text"] for s in segments if s["y"] <= middle <= s["b"] and s["r"] > m["r"])
        if any(s["x"] < m["r"] - 2 and s["y"] <= middle <= s["b"] for s in segments):      # the engine read the mark as a letter
            text = re.sub(r"^\s*[^\w\s]*[Oo0QCGe〇]?[^\w]*(?=\S)", "", text)
        out.append({**{k: m[k] for k in ("x", "y", "r", "b", "selected")}, "text": _repair(text.strip()) or f"choice {n + 1}"})
    return out


def _label(image, box) -> tuple[int, int, int, int] | None:
    """The text inside a drawn button."""
    left, top, right, bottom = box
    inset = max(3, round((bottom - top) * .16))
    left, top, right, bottom = left + inset, top + inset, right - inset, bottom - inset
    if right - left < 4 or bottom - top < 4:
        return None
    face = image.crop((left, top, right, bottom))
    rows = _ink(face, _mode(face), 40)
    ys = [y for y, r in enumerate(rows) if any(r)]
    xs = [x for x in range(face.width) if any(r[x] for r in rows)]
    if not ys:
        return None
    return (max(0, left + xs[0] - 2), max(0, top + ys[0] - 2), left + xs[-1] + 3, top + ys[-1] + 3)


def _dark_on_light(image):
    from PIL import ImageOps
    grey = ImageOps.autocontrast(image.convert("L"))
    return ImageOps.invert(grey) if sum(grey.histogram()[:128]) > grey.width * grey.height / 2 else grey


_TIMES = 5


def _strip(label, scale: float):
    """The label five times on one line: the engine drops a short text that stands alone (measured 2026-12-24)."""
    from PIL import Image
    one = _dark_on_light(label)
    one = one.resize((max(1, round(one.width * scale)), max(1, round(one.height * scale))), Image.LANCZOS)
    gap = round(one.height * .6)
    out = Image.new("L", (_TIMES * (one.width + gap) + gap, one.height * 2), 255)
    for i in range(_TIMES):
        out.paste(one, (gap + i * (one.width + gap), one.height // 2))
    return out


def _once(lines: list[list[dict]]) -> str:
    """The text that a strip repeats: the most frequent of its five parts, by place."""
    words = sorted((w for line in lines for w in line), key=lambda w: w["x"])
    if not words:
        return ""
    whole = _join(words)
    solid = _repair(re.sub(r"\s+", "", whole))
    for n in (_TIMES, _TIMES - 1, _TIMES - 2):
        size = len(solid) // n
        parts = [solid[i * size:(i + 1) * size] for i in range(n)] if size and len(solid) % n == 0 else []
        folded = [_fold(p) for p in parts]
        if parts and max(map(folded.count, folded)) >= n - 1:
            best = max(parts, key=lambda p: folded.count(_fold(p)))
            spaced = re.sub(r"\s+", " ", whole)[:len(whole) // n].strip()
            return spaced if _fold(spaced) == _fold(best) else best
    return ""


# "YuGothM.ttc#1" (Yu Gothic UI) is what 16 draws its questions in on a Chinese Windows (likeness .91 to .96, live pictures of 2026-12-24).
_FONTS = ("YuGothM.ttc#1", "msyh.ttc", "segoeui.ttf", "simhei.ttf", "Deng.ttf", "simsun.ttc", "arial.ttf", "tahoma.ttf")


def _shape(label):
    from PIL import Image
    grey = _dark_on_light(label)
    dark = [255 - v for v in grey.tobytes()]
    w = grey.width
    ys = [y for y in range(grey.height) if max(dark[y * w:(y + 1) * w]) > 110]
    xs = [x for x in range(w) if max(dark[x::w]) > 110]
    if not ys or not xs:
        return None
    cut = grey.crop((xs[0], ys[0], xs[-1] + 1, ys[-1] + 1))
    v = [255 - p for p in cut.resize((40, 24), Image.BILINEAR).tobytes()]
    mean = sum(v) / len(v)
    v = [p - mean for p in v]
    norm = sum(p * p for p in v) ** .5
    return (cut.width / cut.height, [p / norm for p in v]) if norm else None


@lru_cache(maxsize=4096)
def _template(name: str, px: int, text: str):
    from PIL import Image, ImageDraw, ImageFont
    try:
        file, _, face = name.partition("#")
        font = ImageFont.truetype(str(Path(os.environ.get("SystemRoot", "")) / "Fonts" / file), px, index=int(face or 0))
    except OSError:
        return None
    im = Image.new("RGB", (int(font.getlength(text)) + 8, px * 2), "white")
    ImageDraw.Draw(im).text((4, 2), text, font=font, fill="black")
    return _shape(im)


def _by_shape(label) -> tuple[str, float, float] | None:
    """(known label, likeness, distance to the next one): the known labels drawn in the fonts of Windows, compared with the picture.
    Measured 2026-12-24 on 45 labels at three sizes: the right one is always first; labels outside the list reach 0.36 at most."""
    seen = _shape(label)
    if seen is None:
        return None
    known, score = _known(), {}
    best = lambda: sorted(score.items(), key=lambda kv: -kv[1])
    for name in _FONTS:
        first = best()[:2]
        if len(first) == 2 and first[0][1] >= .85 and first[0][1] - first[1][1] >= .3:      # the other fonts cannot change it
            break
        for fold, text in known.items():
            latin = text.isascii()
            if not latin and name in ("segoeui.ttf", "arial.ttf", "tahoma.ttf"):
                continue
            for px in range(max(9, label.height - 5), label.height + 4):
                shape = _template(name, px, text.title() if latin and text != "OK" else text)
                if shape and .8 < shape[0] / seen[0] < 1.25:
                    score[fold] = max(score.get(fold, 0.0), sum(map(mul, shape[1], seen[1])))
    order = best()
    return (known[order[0][0]], order[0][1], order[0][1] - (order[1][1] if len(order) > 1 else 0.0)) if order else None


def _capture(lane, row: dict) -> tuple[Path, object]:
    from PIL import Image
    from .ui_lane import read_bmp, utf16_hex
    folder = Path(lane.root) / "ui-captures"
    folder.mkdir(parents=True, exist_ok=True)
    path = (folder / f"question-{row['handle']}.bmp").resolve()
    shot = lane.call(f"ui_capture:{row['handle']}:{utf16_hex(str(path))}")
    if shot.get("ok") is not True or shot.get("uniform_image"):
        raise BridgeError(f"capture failed: {shot.get('error') or 'the picture is empty'}")
    pixels, w, h = read_bmp(path)
    return path, Image.frombytes("RGB", (w, h), pixels, "raw", "BGRX")


def _mark(image) -> str:
    return hashlib.sha256(image.tobytes()).hexdigest()


def recognise(image, title: str = "") -> tuple[str | None, list[dict], list[dict]] | None:
    """(message text, drawn buttons as {text, x, y, r, b}, drawn choices with `selected`) or None when nothing could be read."""
    from PIL import Image
    found, edge = boxes(image)
    labels = [box for box in (_label(image, b) for b in found) if box]
    known = _known()
    names: list[str | None] = []
    for box in labels:
        shape = _by_shape(image.crop(box))
        names.append(shape[0] if shape and shape[1] >= .5 and shape[2] >= .2 else None)
    with tempfile.TemporaryDirectory(prefix="cubase-question-") as tmp:
        folder = Path(tmp)
        # The message: everything above the buttons (or the whole window), small text three times as large.
        above = image.crop((0, 0, image.width, edge if labels else image.height))
        scale = max(1.0, min(3.0 if image.height < 400 else 2.0, 3800 / max(above.size)))
        pictures = [folder / "message.png"]
        _dark_on_light(above).resize((round(above.width * scale), round(above.height * scale)), Image.LANCZOS).save(pictures[0])
        for n, box in enumerate(labels):      # only a label outside the list needs the slower engine
            for k in () if names[n] else (2.0, 3.0, 1.5):
                pictures.append(folder / f"b{n}-{k}.png")
                _strip(image.crop(box), k).save(pictures[-1])
        try:
            got = _words(pictures, "zh-Hans-CN")
            if got is None:
                got = _words(pictures, "en-US")
        except BridgeError:
            if not any(names):
                raise
            got = None
    if got is None:                            # no text, but the buttons known by their shape can still be pressed
        if not any(names):
            return None
        got = [[] for _ in pictures]
    lines = [[{"t": w["t"], **{k: w[k] / scale for k in "xywh"}} for w in line] for line in got[0]]
    if not labels:
        return (*layout(lines, image.height, title), []) if lines else None
    segments = [s for s in _segments(lines) if not (s["b"] < image.height * .22 and title and _fold(s["text"]) == _fold(title))]
    out, rest = [], iter(got[1:])
    for n, box in enumerate(labels):
        text = names[n]
        reads = [] if text else [t for t in (_once(next(rest)) for _ in range(3)) if t]
        text = text or next((known[_fold(t)] for t in reads if _fold(t) in known), None)
        if text is None and reads:
            text = max(reads, key=lambda t: sum(_fold(t) == _fold(o) for o in reads))
        out.append({"text": text or f"button {n + 1}", "x": box[0], "y": box[1], "r": box[2], "b": box[3]})   # an unread one can still be named
    return "\n".join(_repair(s["text"]) for s in segments) or None, out, _choices(image, edge, segments)


def question(lane, row: dict, *, fresh: bool = False, shot=None) -> dict:
    """The reading of one drawn window. A picture that did not change is not read twice."""
    key, now = (str(lane.root), str(row["handle"])), monotonic()
    same = (row.get("title"), row.get("class"), tuple(row.get("rect") or ()))
    old = _SEEN.get(key)
    if old and old["same"] == same and not fresh and now - old["at"] < _FRESH:
        return old
    got = {"same": same, "at": now, "text": None, "buttons": [], "choices": [], "error": None, "capture": None, "mark": None, "size": None}
    try:
        path, image = (shot or _capture)(lane, row)
        got.update(capture=str(path), mark=_mark(image), size=image.size)
        if old and old["same"] == same and old["mark"] == got["mark"] and old["buttons"]:
            old["at"] = now
            return old
        seen = recognise(image, str(row.get("title") or ""))
        if seen is None:
            raise BridgeError("Windows read no text in the picture (its Chinese or English OCR is needed)")
        got["text"], found, choices = seen
        from ..adapters.channel_strip import _hash
        def place(s):
            box = (max(0, int(s["x"]) - 2), max(0, int(s["y"]) - 2), min(image.width, int(s["r"]) + 3), min(image.height, int(s["b"]) + 3))
            return {"text": s["text"], "box": box, "digest": f"{_hash(image, box):016x}"}
        for n, s in enumerate(found):
            got["buttons"].append({"handle": f"{row['handle']}.b{n}", "id": None, "visible": True, "enabled": True, "drawn": True, **place(s)})
        got["choices"] = [{**place(s), "selected": s["selected"]} for s in choices]
    except (BridgeError, OSError, ValueError, ImportError) as exc:
        got["error"] = str(exc)
    if len(_SEEN) > 32:
        _SEEN.clear()
    _SEEN[key] = got
    return got


def _drawn(rows: list[dict]) -> list[dict]:
    """Modal windows with neither a live button nor a rule of 15 that answers them by key."""
    from ..adapters import load_progress, ui_ops
    hits = []
    for w in rows:
        if not (w.get("visible") and w.get("enabled") and w.get("likely_modal") and w.get("ui_thread")) or w.get("iconic"):
            continue
        left, top, right, bottom = w.get("rect") or (0, 0, 0, 0)
        if (right - left < 80 or bottom - top < 40 or w.get("progress") or load_progress.is_progress(w, opening=True)
                or ui_ops._live(w.get("buttons")) or ui_ops.classify(w)[0]):
            continue
        hits.append(w)
    return [w for w in hits if str(w.get("class", "")).startswith("SteinbergWindowClass")] or hits[:2]


def read(lane, reply: dict) -> dict:
    """A `ui_windows` reply with the drawn questions filled in."""
    if reply.get("ok") is not True or not isinstance(reply.get("windows"), list):
        return reply
    for w in _drawn(reply["windows"]):
        claim = getattr(lane, "_close_label", None)
        capture = (claim is not None and claim[0] == w.get("handle")
                   and not hasattr(lane, "_close_picture"))
        got = question(lane, w, fresh=True) if capture else question(lane, w)
        w.update(drawn=True, text=got["text"], text_source="windows_ocr", capture=got["capture"],
                 buttons=[{k: v for k, v in b.items() if k not in ("box", "digest")} for b in got["buttons"]])
        if capture:
            # Pin by meaning, including the pixels and geometry from this very
            # reading. Later calls to ui_windows (including another client's)
            # can replace _SEEN or reorder the synthetic bN handles.
            from ..adapters import ui_ops
            rule, ordered = ui_ops.classify(w)
            lane._close_picture = None
            if rule == "save_changes" and claim[1] in ("cancel", "dont_save"):
                selected = ordered[ui_ops.DIALOG_RULES[rule]["answers"][claim[1]]]
                matches = [b for b in got["buttons"] if b["handle"] == selected["handle"]
                           and b["text"] == selected["text"]]
                if len(matches) == 1:
                    b = matches[0]
                    lane._close_picture = (claim, b["handle"], b["text"], tuple(got["size"]),
                                           tuple(b["box"]), b["digest"])
        if got["choices"]:
            w["choices"] = [{"text": c["text"], "selected": c["selected"]} for c in got["choices"]]
        if got["error"]:
            w["text_error"] = got["error"]
    return reply


def read_outside(root, rows: list[dict]) -> list[dict]:
    """The same for the read-only list from outside Cubase, used while no bridge answers (a question before the bridge is loaded).
    Reading only: as on 15, an answer needs the bridge."""
    from types import SimpleNamespace

    def shot(lane, row):
        from PIL import Image
        from .ui_lane import bgra_to_png, external_capture
        pixels, w, h = external_capture(int(row["handle"], 16))
        folder = Path(root) / "ui-captures"
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / f"question-{row['handle']}.png"
        path.write_bytes(bgra_to_png(pixels, w, h, max(w, h))[0])
        return path, Image.frombytes("RGB", (w, h), pixels, "raw", "BGRX")
    from ..adapters import load_progress, ui_ops
    for w in rows:
        if (not w.get("likely_modal") or not str(w.get("class", "")).startswith("SteinbergWindowClass") or ui_ops._live(w.get("buttons"))
                or ui_ops.classify(w)[0] or load_progress.is_progress(w, opening=True)):
            continue
        got = question(SimpleNamespace(root=f"outside {root}"), w, shot=shot)
        w.update(drawn=True, text=got["text"], text_source="windows_ocr", capture=got["capture"],
                 buttons=[{k: v for k, v in b.items() if k not in ("box", "digest")} for b in got["buttons"]],
                 **({"choices": [{"text": c["text"], "selected": c["selected"]} for c in got["choices"]]} if got["choices"] else {}),
                 **({"text_error": got["error"]} if got["error"] else {}))
    return rows


# ---- pressing -----------------------------------------------------------------------------------------

def _click(lane, pid: int, window: str, got: dict, button: dict, *, close_answer=None, open_request=None) -> dict:
    prefix = ""
    if open_request is not None:
        if type(open_request) is not int or not 0 < open_request < 2**64 or close_answer is not None:
            return {"ok": False, "posted": False, "error": "unknown_open_request"}
        prefix = f"open_label:open={open_request}:answer=use_new_location:"
    elif close_answer is not None:
        rid, answer = close_answer
        if type(rid) is not int or not 0 < rid < 2**64 or answer not in ("dont_save", "cancel"):
            return {"ok": False, "posted": False, "error": "unknown_close_answer"}
        prefix = f"close_label:close={rid}:answer={answer}:"
    left, top, right, bottom = button["box"]
    w, h = got["size"]
    return lane.call(f"ui_input:{window}:{prefix}label:{pid}:{w}:{h}:{left}:{top}:{right}:{bottom}:{(left + right) // 2}:"
                     f"{(top + bottom) // 2}:{button['digest']}:enable=1")


def press_open_folder(lane, row, request, pid, thread):
    """Resolve only a drawn moved-project question on this open. Never focus or retry."""
    from ..adapters import ui_ops
    if not ui_ops._stock_prompt(row) or not str(row.get("class","")).startswith("SteinbergWindowClass"):
        return {"ok":False,"posted":False,"error":"not_cubase_open_prompt"}
    window = str(row.get("handle") or "")
    if not re.fullmatch(r"[1-9a-f][0-9a-f]*",window) or type(request) is not int or not 0 < request < 2**64:
        return {"ok":False, "posted":False, "error":"unknown_open_question"}
    got = question(lane, row, fresh=True)
    buttons = got.get("buttons") or []
    rule, ordered = ui_ops.classify(dict(row, text=got.get("text"), buttons=buttons, drawn=True))
    index = ui_ops.DIALOG_RULES["project_moved"]["answers"]["use_new_location"]
    if rule!="project_moved" or not ordered or not 0<=index<len(ordered):
        return {"ok":False,"posted":False,"error":"unrecognised_open_question"}
    choice = ordered[index]
    same = [b for b in buttons if (b.get("handle"),b.get("text"))==(choice.get("handle"),choice.get("text"))]
    if (len(same)!=1 or not re.fullmatch(re.escape(window)+r"\.b[0-9]+",str(choice.get("handle") or ""))
            or not same[0].get("digest") or not same[0].get("box")):
        return {"ok":False,"posted":False,"error":"folder_button_unverified"}
    active = lane.call("ui_active_window")
    if active.get("ok") is not True or active.get("pid")!=pid or active.get("thread")!=thread or str(active.get("active_window"))!=window:
        return {"ok":False,"posted":False,"error":"leave_the_inactive_question_to_the_user"}
    return _click(lane,pid,window,got,same[0],open_request=request)


def _row(lane, window: str) -> dict | None:
    reply = lane.call("ui_windows")
    return next((w for w in reply.get("windows") or [] if str(w.get("handle")) == window and w.get("enabled")), None)


def press(lane, command: str, *, background_pid: int | None = None, close_answer=None) -> dict:
    """`ui_press:<w>:<w>.b<n>` and `ui_input:<w>.b<n>:click:...` on a drawn button."""
    handle = command.split(":")[2 if command.startswith("ui_press:") else 1]
    window = handle.partition(".")[0]
    claim = getattr(lane, "_close_label", None)
    if claim is not None or close_answer is not None:
        picture = getattr(lane, "_close_picture", None)
        lane._close_picture = None             # one-shot even if the post is unconfirmed
        if (not picture or claim != picture[0] or background_pid is None or claim[0] != window
                or picture[1] != handle or close_answer is not None and (
                    not isinstance(close_answer, tuple) or len(close_answer) != 2 or close_answer[1] != claim[1])):
            return {"ok": False, "posted": False, "error": "close_button_reading_changed"}
        _, _, text, size, box, digest = picture
        got = {"size": size}
        button = {"handle": handle, "text": text, "box": box, "digest": digest}
    else:
        got = _SEEN.get((str(lane.root), window))
        if got is None:                        # another process of the client listed it
            row = _row(lane, window)
            got = question(lane, row) if row else None
        button = next((b for b in (got or {}).get("buttons", ()) if b["handle"] == handle), None)
    if button is None:                         # 15: dialogTarget, p2_ui_layer_native.inc:134
        return {"ok": False, "posted": False, "error": "control_is_not_a_matching_child_of_the_window"}
    # Measured on 15 (r25): a Steinberg message ignores a press while it is not the active window of Cubase.
    active = lane.call("ui_active_window")
    if background_pid is not None and (active.get("pid") != background_pid or
                                        str(active.get("active_window")) != window):
        # A scoped background close never changes focus to get a button press through.
        return {"ok": False, "posted": False, "error": "leave_the_inactive_question_to_the_user"}
    if str(active.get("active_window")) != window:
        lane.call(f"ui_activate:{window}")
    out = (_click(lane, active.get("pid"), window, got, button, close_answer=close_answer)
           if close_answer is not None else _click(lane, active.get("pid"), window, got, button))
    if close_answer is None and background_pid is None and out.get("ok") is not True and out.get("why") in _CHANGED:
        # Nothing was posted. The picture can differ only by the focus mark: read it again, press the same label of the same text.
        row = _row(lane, window)
        new = question(lane, row, fresh=True) if row else {"text": None, "buttons": []}
        same = [b for b in new["buttons"] if b["text"] == button["text"]]
        texts = [_fold(q["text"] or "") for q in (new, got)]
        alike = SequenceMatcher(None, *texts, False).ratio() if all(texts) else 0.0      # two readings of one text differ a little; two unread ones prove nothing
        if len(same) != 1 or alike < .75:      # another question took its place: the answer was not given to it (15: :134, a button of another window)
            return {**out, "error": "the_question_changed_since_it_was_read"}
        out = _click(lane, active.get("pid"), window, new, same[0])
    if out.get("ok") is True:
        out.update(target=handle, queued=True, button_text=button["text"], press_via="posted click on the drawn button")
    return out


def answer(lane, wanted: str, **where) -> dict:
    """ui_ops.answer_dialog, then the request that waited for it. The answer may also be one of the drawn `choices`: that choice is
    set and the only button that is not a cancel is pressed, as a person does it."""
    from ..adapters import ui_ops
    out = ui_ops.answer_dialog(lane, wanted, **where)
    if out.get("status") != "refused" or out.get("pressed"):
        return settle(lane, out)
    handle = where.get("handle")
    hits = [(key[1], got, c) for key, got in _SEEN.items() if key[0] == str(lane.root) and handle in (None, key[1])
            and monotonic() - got["at"] < 2 * _FRESH for c in got["choices"] if _fold(c["text"]) == _fold(wanted)]
    if len(hits) != 1:                                   # never the nearest one: 启用 and 停用 are one character apart
        listed = [c["text"] for key, got in _SEEN.items() if key[0] == str(lane.root) and handle in (None, key[1])
                  and monotonic() - got["at"] < 2 * _FRESH for c in got["choices"]]
        return {**out, "choices": listed} if listed else out
    window, got, choice = hits[0]

    def again(now: dict) -> dict | None:                 # by its place: another highlight may be read a little differently
        return next((c for c in now["choices"] if all(abs(a - b) <= 4 for a, b in zip(c["box"][:2], choice["box"][:2]))), None)
    row = _row(lane, window)
    done = [b["text"] for b in got["buttons"] if _fold(b["text"]) not in ("取消", "cancel")]
    if row is None or len(done) != 1:
        return out
    if choice["selected"] is not True:
        active = lane.call("ui_active_window")
        if str(active.get("active_window")) != window:      # a changed focus mark must not change the picture between reading and click
            lane.call(f"ui_activate:{window}")
            got = question(lane, row, fresh=True)
            choice = again(got) or choice
        clicked = _click(lane, active.get("pid"), window, got, choice)
        if clicked.get("ok") is not True:
            return {**out, "error": clicked.get("error") or "the choice could not be set"}
        deadline = monotonic() + 3.0
        while True:
            seen = question(lane, row, fresh=True)
            now = again(seen)
            if now and now["selected"]:
                break
            if monotonic() >= deadline:                      # an unknown mark is no proof: a highlight changes the picture too
                unknown = now is None or now["selected"] is None
                return {"status": "incomplete", "pressed": False, "dialog": window, "choice": choice["text"], "capture": seen["capture"],
                        "error": ("The choice was clicked, but the picture does not show clearly which choice is set. " if unknown else
                                  "The choice was clicked but does not show as set. ")
                                 + f"The question is still open. Look at the picture in `capture`; when it is right, answer '{done[0]}'."}
            sleep(.1)
    out = ui_ops.answer_dialog(lane, done[0], handle=window)
    if out.get("status") == "refused" and out.get("rule") and len(ui_ops.DIALOG_RULES[out["rule"]]["answers"]) == 1:
        out = ui_ops.answer_dialog(lane, next(iter(ui_ops.DIALOG_RULES[out["rule"]]["answers"])), handle=window)   # the rule's own word for it
    return settle(lane, {**out, "choice": choice["text"]})


# ---- a request that waits -----------------------------------------------------------------------------

class QuestionOpen(BridgeError):
    """Cubase asks something inside a request. `dialogs` holds the rows of ui_ops.dialogs."""
    dialogs: list


def _open_questions(session) -> tuple[dict, list[dict]]:
    from ..adapters import load_progress, ui_ops
    from .ui_lane import UiLane
    lane = UiLane(session.request.parent, 3.0, **session._lane_pin())
    status = lane.call("ui_status")
    reply = lane.call("ui_windows")
    rows = [w for w in reply.get("windows") or [] if not w.get("progress") and not load_progress.is_progress(w, opening=True)]
    # Retain the handles of live modal windows even when no button text can be read. Never infer an answer.
    handles = {w.get("handle") for w in rows if w.get("visible") is True and w.get("enabled") is True
               and w.get("likely_modal") is True and w.get("handle")}
    return {**status, "_live_modals": handles}, (ui_ops.dialogs(rows) if reply.get("drawn_controls") == "client" else [])


def _describe(dialogs: list[dict], fallback: str = "") -> str:
    parts = []
    for d in dialogs[:3]:
        text = " ".join(str(d.get("text") or "").split())
        names = d.get("answers") or d.get("buttons") or []
        parts.append(f"\"{d.get('title') or 'untitled'}\"" + (f": {text}" if text else "")
                     + (f" [answers: {', '.join(map(str, names))}]" if names else " [no readable button]") + f" (window {d.get('handle')})")
    return "; ".join(parts) or f"\"{fallback or 'untitled'}\""


_HOW = "Answer it with cubase_ui(action='answer_dialog', answer=..., window=...), or in Cubase."


_ASKED: dict[str, dict] = {}               # mailbox -> the early answer being followed
_WATCHER = 3.0                             # the bridge's own watcher (lane only16) answers what it knows within this time


def _save_interim(reply, request_id):
    """The service's own timed, same-id announcement. A progress/loading window is never an answer request."""
    if not (reply.get("id") == request_id and reply.get("interim") is True and
            reply.get("final_reply_follows_under_this_id") is True and
            reply.get("error") == "host_window_waits_for_a_person_during_save"):
        return None
    from ..adapters import load_progress
    row = reply.get("window")
    if not isinstance(row, dict) or not row.get("handle") or row.get("progress") or load_progress.is_progress(row, opening=True):
        return None
    return {"handle": row["handle"], "title": row.get("title") or reply.get("window_title"),
            "class": row.get("class"), "answers": [], "answer_required_by_user": True}


def _save_waiting(seen, request_id, status):
    dialog = seen.get("save_dialog") if seen and seen.get("id") == request_id else None
    return dialog if (dialog and status.get("main_lane_busy") is True and
                      status.get("main_lane_last_request") == request_id and
                      dialog["handle"] in status.get("_live_modals", ())) else None


def interim(session, request_id: int, reply: dict, writes: bool) -> None:
    """The early answer of the bridge: the request is still inside Cubase, which shows a question. Returns while the question may
    still be answered by the bridge itself or is gone (the caller waits on, as 15 waits for a running request, mailbox.py:569);
    raises when it stands and waits for the caller."""
    root, now = str(session.request.parent), monotonic()
    seen = _ASKED.get(root)
    if seen is None or seen["id"] != request_id:
        seen = _ASKED[root] = {"id": request_id, "next": now + _WATCHER}
    if now < seen["next"]:
        return
    seen["next"] = now + 1.0
    dialogs: list[dict] = []
    seen["save_dialog"] = _save_interim(reply, request_id)
    try:
        status, dialogs = _open_questions(session)
        if not dialogs:
            current = _save_waiting(seen, request_id, status)
            if not current:
                return   # already answered, a transient progress window, or a different request
            dialogs = [current]
    except (BridgeError, OSError, ValueError):
        pass                                   # the window lane is silent: the early answer itself names the window
    if seen["save_dialog"] and _final(root, request_id) is not None:
        return  # the same-id final arrived while reading the window
    _WAITING[root] = request_id
    error = QuestionOpen(
        f"Cubase waits for an answer inside request {request_id}: {_describe(dialogs, str(reply.get('window_title') or ''))}. {_HOW} "
        "The request then finishes by itself: do not send it again.", outcome="unknown" if writes else "not_submitted", request_id=request_id)
    error.dialogs = dialogs
    error.automatic_retry_allowed = False
    error.do_not_replay = True
    raise error


def _final(root: str, request_id: int) -> dict | None:
    with suppress(OSError, ValueError):
        reply = json.loads((Path(root) / "bridge-response.json").read_text(encoding="utf-8"))
        if isinstance(reply, dict) and type(reply.get("id")) is int and reply["id"] >= request_id and not reply.get("interim"):
            return reply
    return None


def before(session) -> None:
    """First step of an exchange: while an earlier request waits for an answer, say so at once. Host behaviour: the main lane takes no
    request before that answer; 15 ends the same call after its timeout with "Cubase did not reply". No open question: the call goes on."""
    root = str(session.request.parent)
    waiting = _WAITING.get(root)
    if waiting is None:
        return
    if _final(root, waiting) is None:
        try:
            status, dialogs = _open_questions(session)
        except (BridgeError, OSError, ValueError):
            status, dialogs = {}, []
        if not dialogs and (pending := _save_waiting(_ASKED.get(root), waiting, status)):
            dialogs = [pending]
        if status.get("main_lane_busy") is True and status.get("main_lane_last_request") == waiting and not dialogs:
            return                             # answered, still at work: the call waits its turn
        if status.get("main_lane_busy") is True and status.get("main_lane_last_request") == waiting:
            error = QuestionOpen(f"Nothing was sent. Cubase still works on request {waiting} and waits for an answer: {_describe(dialogs)}. {_HOW}",
                                 outcome="not_submitted", request_id=waiting)
            error.dialogs = dialogs
            error.automatic_retry_allowed = False
            error.do_not_replay = True
            raise error
    _WAITING.pop(root, None)
    _ASKED.pop(root, None)


def _still_held(session, request_id: int, payload: bytes) -> bool:
    """True: the bridge held this request back until Cubase closes its open modulation step, never took it, and it is withdrawn now."""
    try:
        if _open_questions(session)[0].get("held_request") != request_id:
            return False
        session._remove_own_request(payload)
        sleep(1.2)                                   # the bridge calls it held for 1 s after it last saw the file
        if session.request.exists() and session.request.read_bytes() == payload:
            return False
        status = _open_questions(session)[0]
        return status.get("held_request") is None and status.get("main_lane_last_request") not in (None, request_id)
    except (BridgeError, OSError, ValueError):
        return False


def not_taken(session, request_id: int, payload: bytes) -> None:
    """At the end of the wait: raises when Cubase never took this request because it still works on another one."""
    if not session.request.parent.name.startswith("c16"):
        return
    if _still_held(session, request_id, payload):
        error = QuestionOpen(f"Cubase did not take request {request_id}, and it was withdrawn: Cubase still has its last modulation step open. "
                             "Nothing was written.", outcome="not_submitted", request_id=request_id)
        error.dialogs = []
        raise error
    try:
        status, dialogs = _open_questions(session)
        if not dialogs or status.get("main_lane_busy") is not True or status.get("main_lane_last_request") == request_id:
            return
        session._remove_own_request(payload)
        if session.request.exists() and session.request.read_bytes() == payload:
            return
        status = _open_questions(session)[0]          # after the file is gone: it can not be taken any more
    except (BridgeError, OSError, ValueError):
        return
    if status.get("main_lane_busy") is True and status.get("main_lane_last_request") != request_id:
        error = QuestionOpen(f"Cubase did not take request {request_id}, and it was withdrawn. Cubase waits for an answer: {_describe(dialogs)}. {_HOW}",
                             outcome="not_submitted", request_id=request_id)
        error.dialogs = dialogs
        raise error


def settle(lane, answered: dict, seconds: float = 10.0) -> dict:
    """After an answer: the result of the request that waited for it, or the next question."""
    from ..adapters import ui_ops
    root = str(lane.root)
    waiting = _WAITING.get(root)
    if waiting is None or not answered.get("dialog_closed"):
        return answered
    deadline = monotonic() + seconds
    while True:
        reply = _final(root, waiting)
        if reply is not None:
            _WAITING.pop(root, None)
            _ASKED.pop(root, None)
            if reply.get("id") != waiting:
                return answered
            return {**answered, "finished_request": {"request_id": str(waiting), **{
                k: v for k, v in reply.items() if k not in ("id", "pid", "thread", "protocol") and not isinstance(v, (dict, list))}}}
        if monotonic() >= deadline:
            break
        sleep(.1)
    out = {**answered, "request_still_running": str(waiting)}
    with suppress(BridgeError, OSError, ValueError):
        more = ui_ops.dialogs(ui_ops.windows(lane))
        if more:
            out["next_dialogs"] = more
    return out


__all__ = ["QuestionOpen", "read", "press", "layout", "question", "recognise", "boxes", "interim", "before", "not_taken", "settle", "answer", "marks", "read_outside"]
