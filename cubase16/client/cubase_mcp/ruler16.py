"""Observe the bar labels on the Project ruler. No inferred labels or additional host commands."""
import re
from pathlib import Path

def _read_numbers(text, count):
    # Windows OCR often joins neighbouring labels. Require every character to
    # agree with one increasing bar series, independent of the requested span.
    digits = ''.join(text.split())
    if not 3 <= count <= 128 or not re.fullmatch('[0-9]+', digits) or len(digits) > 6 * count:
        return []
    found = []
    for width in range(1, min(len(digits) // count, 6) + 1):
        start = int(digits[:width])
        for step in (1, 2, 4, 8, 16, 32, 64, 128, 256):
            series = list(range(start, start + step * count, step))
            if ''.join(map(str, series)) == digits:
                found.append(series)
    return found[0] if len(found) == 1 else []

def _bands(gray):
    import numpy as np
    h, w = gray.shape
    y0 = max(1, int(h * 0.038))
    y1 = min(h - 1, int(h * .34), 480)
    x0, x1 = int(w * .09), int(w * .989)
    # Full-height bar dividers align on the same baseline; subdivision marks do not.
    strip = gray[y0:y1, x0:x1]
    if strip.size == 0:
        return
    bright = strip > 150
    delta = np.diff(bright.view(np.int8), axis=0, prepend=np.int8(0), append=np.int8(0))
    xx, top = np.nonzero(delta.T == 1)
    _, bottom = np.nonzero(delta.T == -1)
    height = bottom - top
    mask = (height >= 17) & (height <= 82)
    groups = {}
    for x, y, length in zip(xx[mask], bottom[mask], height[mask]):
        groups.setdefault(int(y + y0), []).append((int(x + x0), int(length)))
    for base, items in sorted(groups.items(), key=lambda p: -len(p[1])):
        if len(items) < 3:
            break
        length = int(np.median([v for _, v in items]))
        xs = []
        for x, d in items:
            if abs(d-length) > max(2, length*.16):
                continue
            if xs and x - xs[-1] < max(3, length // 8):
                xs[-1] = x
            else:
                xs.append(x)
        if len(xs) < 3 or xs[-1]-xs[0] < w*.18:
            continue
        gaps = np.diff(xs)
        typical = float(np.median(gaps))
        if typical < length*.65:
            continue
        # Crops can include panel borders or a cursor. Retain the most
        # complete line of equidistant marks, allowing raster rounding.
        groups_x = np.split(np.asarray(xs), np.where(abs(gaps-typical) > max(3,typical*.05))[0]+1)
        for group in sorted(groups_x,key=len,reverse=True):
            if not 3 <= len(group) <= 128 or group[-1]-group[0] < w*.17:
                continue
            yield base, length, group, typical

def _digits(gray, base, length, group, width):
    import numpy as np
    strips=[]
    for x in group:
        segment = gray[base-round(length*.58):base-1,
                       x+max(2,round(length*.11)):x+min(round(width)-2,round(length*1.6))]
        if segment.size == 0:
            return None
        ink = segment > max(142, float(np.median(segment)) + 46)
        rows = np.flatnonzero(ink.any(axis=1))
        cols = np.flatnonzero(ink.any(axis=0))
        if not len(rows) or not len(cols) or cols[0]>length*.4 or rows[-1]-rows[0] < length*.17:
            return None
        strips.append(np.pad(ink[:,cols[0]:cols[-1]+1], ((3,3),(1, max(3, round(length*.10)))),constant_values=False))
    return np.uint8(~np.concatenate(strips,axis=1))*255

def detect(path):
    """Join captured label crops for OCR. No assumptions about requested bars or track pane width."""
    import tempfile
    import numpy as np
    from PIL import Image
    from .adapters.win_ocr import recognize
    with Image.open(path) as frame:
        gray = np.asarray(frame.convert('L'))
    result = []
    line = None
    for i, (bottom,height,xs,gap) in enumerate(_bands(gray)):
        if i >= 6 or (line and line[0] != bottom):
            break
        strip = _digits(gray,bottom,height,xs,gap)
        if strip is None:
            continue
        with tempfile.TemporaryDirectory(prefix='view16-') as d:
            p = Path(d)/'ruler.png'
            Image.fromarray(strip).save(p)
            doc = recognize(p,'en-US',region='0,0,1,1',scale=max(1,min(3, 9000//strip.shape[1])))
        if not doc:
            continue
        bars = _read_numbers(''.join(v['text'] for v in doc['lines']),len(xs))
        if bars:
            step = bars[1] - bars[0]
            if line is None:
                line = (bottom, bars[0], float(xs[0]), step, gap)
            if step == line[3] and abs(gap-line[4]) <= 3:
                expected = line[2] + (bars[0]-line[1]) * line[4] / step
                if abs(expected - float(xs[0])) <= max(6, gap*.12):
                    result.extend(bars)
    return sorted(set(result))

def coverage(bars, start, end, grid=None):
    """Check only whether ticks seen on the ruler bound the entire musical request."""
    from .musical_notation import parse_position
    from .core.music import Position
    def bar(value, right):
        try:
            p = parse_position(value, allow_seconds=True)
        except (ValueError, TypeError):
            return None
        if not isinstance(p, Position):
            return None
        if right and p.beat_tick:
            # Three-field positions allow past-beat offsets. Without a
            # reliable bound on this beat, don't extrapolate the ending bar.
            meters = (grid or {}).get("meter_changes") or ()
            applicable = [m for m in meters if m.get("bar",p.bar+1)<=p.bar]
            if not applicable:
                return None
            meter = applicable[-1]
            unit = meter.get("denominator")
            ppq = grid.get("ticks_per_quarter")
            if not unit or not ppq or p.beat_tick*unit >= ppq*4:
                return None
        return p.bar + int(right and (p.beat != 1 or p.beat_tick != 0))
    a,b=bar(start, False),bar(end, True)
    if a is None or b is None or len(bars)<2:
        return None
    return True if bars[0]<=a<=b<=bars[-1] else None
