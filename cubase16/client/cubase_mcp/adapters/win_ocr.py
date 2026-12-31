"""Read text from an in-process window capture with Windows' built-in OCR (Windows.Media.Ocr, zh-Hans).

Steinberg-drawn dialog bodies are not standard controls, so their message text is only readable from pixels.
Used only to CONFIRM a dialog's identity before a narrow, whitelisted answer; any failure means "not confirmed".
"""

from __future__ import annotations

from pathlib import Path
import atexit
import base64
from collections import OrderedDict
import hashlib
import json
import os
import queue
import threading
import re
import subprocess
import tempfile

def windows_powershell() -> str:
    """Use only the system executable. Respect local script execution policy."""
    system = Path(os.environ.get("SystemRoot", ""))
    if not system.is_absolute():
        raise OSError("Windows system folder unavailable")
    return str(system / "System32/WindowsPowerShell/v1.0/powershell.exe")


_SCRIPT = r"""
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
$null = [Windows.Media.Ocr.OcrEngine, Windows.Foundation, ContentType = WindowsRuntime]
$null = [Windows.Graphics.Imaging.BitmapDecoder, Windows.Graphics, ContentType = WindowsRuntime]
$null = [Windows.Globalization.Language, Windows.Globalization, ContentType = WindowsRuntime]
$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
function Await($op, [Type]$t) { $task = $asTask.MakeGenericMethod($t).Invoke($null, @($op)); $task.Wait(-1) | Out-Null; $task.Result }
$engines = @{}
while (($request = [Console]::ReadLine()) -ne $null) {
  $stream = $null
  $bitmap = $null
  try {
    $data = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($request)) | ConvertFrom-Json
    $Path = [string]$data.path
    $Lang = [string]$data.lang
    $Region = [string]$data.region
    $scale = [int]$data.scale
    $engine = $engines[$Lang]
    if (-not $engine) {
      $engine = [Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage((New-Object Windows.Globalization.Language $Lang))
      if (-not $engine) {
        if ($data.group_words) {
          $missing = '{"text":"","words":[],"lines":[],"language_unavailable":true}'
          [Console]::WriteLine([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($missing)))
          continue
        }
        throw "unsupported OCR language"
      }
      $engines[$Lang] = $engine
    }
    $file = Await ([Windows.Storage.StorageFile]::GetFileFromPathAsync($Path)) ([Windows.Storage.StorageFile])
    $stream = Await ($file.OpenAsync([Windows.Storage.FileAccessMode]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
    $decoder = Await ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
    if ($Region) {
      # Deploy 31: OCR one region (fractions x0,y0,x1,y1 of the image), scaled x3 for small UI text.
      $f = $Region.Split(",") | ForEach-Object { [double]::Parse($_, [Globalization.CultureInfo]::InvariantCulture) }
      $w = [uint32]$decoder.PixelWidth * $scale; $h = [uint32]$decoder.PixelHeight * $scale
      $t = New-Object Windows.Graphics.Imaging.BitmapTransform
      $t.ScaledWidth = $w; $t.ScaledHeight = $h
      $t.InterpolationMode = [Windows.Graphics.Imaging.BitmapInterpolationMode]::Fant
      $b = New-Object Windows.Graphics.Imaging.BitmapBounds
      $b.X = [uint32]($f[0] * $w); $b.Y = [uint32]($f[1] * $h)
      $b.Width = [uint32](($f[2] - $f[0]) * $w); $b.Height = [uint32](($f[3] - $f[1]) * $h)
      $t.Bounds = $b
      $bitmap = Await ($decoder.GetSoftwareBitmapAsync([Windows.Graphics.Imaging.BitmapPixelFormat]::Bgra8, [Windows.Graphics.Imaging.BitmapAlphaMode]::Premultiplied, $t, [Windows.Graphics.Imaging.ExifOrientationMode]::IgnoreExifOrientation, [Windows.Graphics.Imaging.ColorManagementMode]::DoNotColorManage)) ([Windows.Graphics.Imaging.SoftwareBitmap])
    } else {
      $bitmap = Await ($decoder.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])
    }
    $result = Await ($engine.RecognizeAsync($bitmap)) ([Windows.Media.Ocr.OcrResult])
    $lines = @(foreach ($line in $result.Lines) {
      $rects = @(foreach ($word in $line.Words) { $word.BoundingRect })
      $first = $rects[0]
      $last = $rects[-1]
      [PSCustomObject]@{text=$line.Text; x=$first.X; y=$first.Y; r=($last.X+$last.Width); h=$first.Height}
    })
    $words = @(foreach ($line in $result.Lines) {
      foreach ($word in $line.Words) {
        $b = $word.BoundingRect
        [PSCustomObject]@{s=$word.Text; x=$b.X; y=$b.Y; w=$b.Width; h=$b.Height}
      }
    })
    $payload = @{text=$result.Text; lines=$lines; words=$words}
    if ($data.group_words) { $payload["line_counts"] = @(foreach ($line in $result.Lines) { @($line.Words).Count }) }
    $json = ConvertTo-Json -Compress -Depth 5 -InputObject $payload
    $reply = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  } catch {
    $reply = "error"
  } finally {
    if ($bitmap) { $bitmap.Dispose() }
    if ($stream) { $stream.Dispose() }
  }
  [Console]::WriteLine($reply)
}
"""

class _Worker:
    """One private, lazy OCR process per client. No captured image leaves the machine."""

    def __init__(self):
        self.lock = threading.Lock()
        self.child = self.script_dir = None
        self.cache = OrderedDict()

    def start(self):
        self.script_dir = tempfile.TemporaryDirectory(prefix="cubase-mcp-ocr-")
        script = Path(self.script_dir.name) / "ocr.ps1"
        script.write_text(_SCRIPT, encoding="utf-8-sig")
        self.child = subprocess.Popen(
            [windows_powershell(), "-NoProfile", "-NonInteractive", "-File", str(script)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        self.responses = queue.Queue()
        threading.Thread(target=self.read, args=(self.child.stdout, self.responses),
                         name="Cubase OCR response", daemon=True).start()

    @staticmethod
    def read(pipe, responses):
        try:
            for line in pipe:
                responses.put(line.strip())
        except (ValueError, OSError):
            pass
        finally:
            pipe.close()
            responses.put(None)

    def close(self):
        child, self.child = self.child, None
        if child is not None:
            try:
                child.stdin.close()
                child.wait(timeout=.4)
            except (OSError, subprocess.TimeoutExpired):
                if child.poll() is None:
                    child.kill()
                    child.wait(timeout=2)
        if self.script_dir is not None:
            self.script_dir.cleanup()
            self.script_dir = None

    def request(self, frame, timeout):
        for attempt in range(2):
            try:
                if self.child is None:
                    self.start()
                self.child.stdin.write(frame)
                self.child.stdin.flush()
                answer = self.responses.get(timeout=timeout)
                if answer == b"error":
                    return None  # bad image or missing language; restarting cannot help
                if not answer:
                    raise EOFError
                doc = json.loads(base64.b64decode(answer, validate=True))
                if not (isinstance(doc, dict) and isinstance(doc.get("lines"), list)
                        and isinstance(doc.get("words"), list) and isinstance(doc.get("text"), str)):
                    raise ValueError
                return doc
            except (EOFError, OSError, ValueError, queue.Empty):
                self.close()
        return None

    @staticmethod
    def digest(path):
        with path.open("rb") as source:
            return hashlib.file_digest(source, "sha256").digest()

    def recognize(self, path, lang, region, scale, timeout, *, group_words=False):
        try:
            with self.lock:
                key = (self.digest(path), lang, region, scale, group_words)
                if key in self.cache:
                    self.cache.move_to_end(key)
                    return self.cache[key]
                data = dict(path=str(path), lang=lang, region=region, scale=scale)
                if group_words:
                    data["group_words"] = True
                frame = base64.b64encode(json.dumps(data).encode("utf-8")) + b"\n"
                doc = self.request(frame, timeout)
                if doc is None or self.digest(path) != key[0]:
                    return None
                self.cache[key] = doc
                if len(self.cache) > 8:
                    self.cache.popitem(last=False)
                return doc
        except (OSError, subprocess.SubprocessError):
            return None


_WORKER = _Worker()
atexit.register(_WORKER.close)


def grouped_words(path, lang, *, timeout=60.):
    """Word boxes in their native lines for an image already scaled by the caller."""
    doc = _WORKER.recognize(Path(path).resolve(), lang, "", 1, timeout, group_words=True)
    if doc is None:
        raise OSError("OCR did not produce a response")
    if doc.get("language_unavailable") is True:
        return None
    counts, words = doc.get("line_counts"), doc["words"]
    if (not isinstance(counts, list) or len(counts) != len(doc["lines"])
            or any(type(n) is not int or n < 0 for n in counts) or sum(counts) != len(words)):
        raise ValueError("Incomplete OCR word boundaries")
    cursor = iter(words)
    return [[next(cursor) for _ in range(n)] for n in counts]


def recognize(path, lang, *, timeout=30., region="", scale=3):
    return _WORKER.recognize(Path(path).resolve(), lang, region, scale, timeout)


def ocr_image(path: Path, lang: str = "zh-Hans-CN", timeout: float = 30.0,
              region: tuple[float, float, float, float] | None = None) -> str | None:
    """OCR lines of an image file (BMP/PNG/JPG), or None when OCR is unavailable or failed.

    region: (x0, y0, x1, y1) fractions of the image to read (scaled x3 first), e.g. a plug-in's preset-name field."""
    if region is not None:
        x0, y0, x1, y1 = (float(v) for v in region)
        if not (0.0 <= x0 < x1 <= 1.0 and 0.0 <= y0 < y1 <= 1.0):
            raise ValueError("region must be fractions x0 < x1, y0 < y1 within 0..1")
    crop = ",".join(f"{v:.4f}" for v in (x0,y0,x1,y1)) if region is not None else ""
    result = recognize(path, lang, timeout=timeout, region=crop)
    if result is None:
        return None
    return "".join(line["text"] + "\r\n" for line in result["lines"])


def compact(text: str) -> str:
    """OCR-tolerant comparison form: casefold, no whitespace or quotes, dash-like marks as '-'."""
    text = re.sub(r"\s+", "", text or "").casefold()
    text = re.sub(r"[_‐-―−]", "-", text)
    return re.sub(r"[\"'‘’“”《》「」『』`]", "", text)
