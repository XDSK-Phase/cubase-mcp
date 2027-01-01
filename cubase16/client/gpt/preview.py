"""Explicit local WAV delivery for the dedicated Codex client. No audio device or tap access."""
from base64 import b64encode
from contextvars import ContextVar
from hashlib import sha256
from io import BytesIO
from math import isfinite
from pathlib import Path
from typing import Any, Literal

from mcp.types import AudioContent
from mcp.server.mcpserver.exceptions import ToolError

from ..cubase_mcp.adapters.wav_verify_ops import TerminalSignal, _verified_clip
from ..cubase_mcp.core.wav_preview import render_clip
from ..cubase_mcp.core.wav_timbre import analyze_wav_timbre

_blocks = ContextVar("cubase_audio_blocks", default=None)


def collecting():
    return _blocks.get() is not None


def collect_live(result, payload):
    """Keep the original float tap bytes, in order, only for an explicit batch request."""
    batch = _blocks.get()
    if batch is None:
        return
    clips = [item for item in result.content if isinstance(item, AudioContent)]
    if clips:
        payload["audio_indices"] = list(range(len(batch), len(batch)+len(clips)))
        batch.extend(clips)


def _range(start, duration, gain):
    if (not isfinite(start) or start < 0 or not isfinite(gain) or
            duration is not None and (not isfinite(duration) or duration <= 0)):
        raise ToolError("Use finite gain_db, nonnegative start_seconds and positive duration_seconds.")
    return start, duration, gain


def _clip(source, window, *, describe=False):
    batch = _blocks.get()
    if batch is None:
        raise ValueError("No audio response is active.")
    with BytesIO() as dst:
        info = render_clip(source, dst, *window)
        wav = dst.getvalue()
    if describe:
        timbre = analyze_wav_timbre(wav)
        if timbre is not None:
            info.update(timbre=timbre, timbre_source="preview_clip")
    block = AudioContent(type="audio", mimeType="audio/wav", data=b64encode(wav).decode("ascii"))
    info.update(delivery="audio", audio_index=len(batch), audio_sha256=sha256(wav).hexdigest(),
                encoding="pcm16", local_playback=False)
    batch.append(block)
    return info


def _optional(source, window):
    """A failed preview must never erase a completed export, baseline verification or synth job."""
    try:
        return dict(status="ready", **_clip(source, window))
    except Exception as exc:
        return dict(status="unavailable", reason=str(exc) or type(exc).__name__,
                    next="Use media_preview with delivery='audio' and the existing WAV. Do not rerun the job.")


def _replace(server, fn, note):
    old = server._tool_manager.get_tool(fn.__name__)
    server.remove_tool(fn.__name__)
    server.add_tool(fn, description=(old.description or "") + " " + note,
                    annotations=old.annotations, structured_output=True)


def install(server, studio):
    """Run only inside the opted-in full client's existing extension attachment."""
    from ..cubase_mcp.server import _IN_BATCH
    media = server._tool_manager.get_tool("media_preview").fn
    verify = server._tool_manager.get_tool("wav_export_verify").fn
    synth = server._tool_manager.get_tool("synth_patch").fn

    def media_preview(action: Literal["start", "stop"], media_id: str | None = None,
                      start_seconds: float = 0.0, duration_seconds: float | None = None,
                      gain_db: float = 0.0, delivery: Literal["local", "audio"] = "local") -> dict[str, Any]:
        if delivery == "local":
            return media(action, media_id, start_seconds, duration_seconds, gain_db)
        if action != "start" or not media_id:
            raise ToolError("Use start with media_id for audio. Stop only controls local Windows playback.")
        window = _range(start_seconds, duration_seconds, gain_db)
        try:
            path = studio._media_path(media_id)
            return dict(status="ready", media_id=media_id, name=path.name, **_clip(path, window, describe=True))
        except (ValueError,OSError) as exc:
            raise ToolError(str(exc)) from exc

    def wav_export_verify(action: Literal["baseline", "verify", "inspect"],
                          path: str | None = None, baseline_id: str | None = None,
                          owner: str | None = None, attempt: str | None = None,
                          terminal: TerminalSignal = "UNKNOWN", measure_loudness: bool = False,
                          delivery: Literal["metadata", "audio"] = "metadata", start_seconds: float = 0.,
                          duration_seconds: float | None = None, gain_db: float = 0.) -> dict[str, Any]:
        args = (action, path, baseline_id, owner, attempt, terminal, measure_loudness)
        if delivery == "metadata":
            if start_seconds or duration_seconds is not None or gain_db:
                raise ToolError("Set delivery='audio' to request a WAV window.")
            return verify(*args)
        if action == "baseline" or (action == "inspect" and (not path or Path(path).is_dir())):
            raise ToolError("Use inspect on one WAV, or verify with baseline_id, for audio.")
        window = _range(start_seconds, duration_seconds, gain_db)
        take = []
        token = _verified_clip.set(take)
        try:
            out = verify(*args)
        finally:
            _verified_clip.reset(token)
        if take and take[0][:2] == (out.get("path"), out.get("sha256")):
            out["audio"] = _optional(take[0][2], window)
        else:
            out["audio"] = dict(status="unavailable", reason=out.get("file") or "no_verified_audio")
        return out

    def synth_patch(jobs: dict[str, Any] | list[dict[str, Any]], delivery: Literal["metadata", "audio"] = "metadata",
                    start_seconds: float = 0., duration_seconds: float | None = None,
                    gain_db: float = 0.) -> dict[str, Any]:
        items = [jobs] if isinstance(jobs, dict) else jobs
        wants = {}
        for i, job in enumerate(items):
            if job.get("action") not in ("audition", "preview"):
                continue
            mode = job.get("delivery", delivery)
            if mode not in ("metadata", "audio"):
                raise ToolError(f"jobs[{i}].delivery must be audio or metadata.")
            if mode == "audio":
                wants[i] = _range(start_seconds, duration_seconds, gain_db)
        if not wants:
            if delivery == "audio" or start_seconds or duration_seconds is not None or gain_db:
                raise ToolError("Select at least one audition or preview job with delivery='audio'.")
            return synth(jobs)
        out = synth(jobs)
        for row in out.get("results", []):
            i = row.get("index")
            if i not in wants:
                continue
            is_preview = items[i]["action"] == "preview"
            path = row.get("path") if is_preview else row.get("output")
            if (row.get("status") == ("ok" if is_preview else "saved") and
                    isinstance(path, str) and Path(path).suffix.lower() == ".wav"):
                row["audio"] = _optional(Path(path), wants[i])
        return out

    _replace(server, media_preview,
             "For Codex hearing without speaker playback use action='start', media_id=sound_id or an absolute WAV "
             "path, delivery='audio'. Optional start_seconds, duration_seconds and gain_db. Also works inside cubase_batch.")
    _replace(server, wav_export_verify,
             "Codex: delivery='audio' on inspect or verify returns audio from the same verified bytes. "
             "Optional start_seconds, duration_seconds and gain_db apply only to the audition.")
    _replace(server, synth_patch,
             "Codex: delivery='audio' on the call or individual audition/preview jobs attaches the saved WAVs "
             "in result order. Optional window and gain affect only the attached audio, never the saved file.")

    inner = server.call_tool

    async def dispatch(name, arguments, context=None):
        if _IN_BATCH.get() or name not in ("media_preview", "wav_export_verify", "synth_patch", "cubase_batch"):
            return await inner(name, arguments, context)
        # Context-local across concurrent calls and worker threads. Keep PCM out
        # of structured content, projections, batch references and receipt text.
        blocks = []
        token = _blocks.set(blocks)
        try:
            result = await inner(name, arguments, context)
            if blocks and not result.is_error:
                result.content.extend(blocks)
            return result
        finally:
            _blocks.reset(token)
    server.call_tool = dispatch
