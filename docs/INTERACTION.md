# Multi-Channel Mixdown & Large-Project Interaction

This guide covers multi-channel stem export (`audio_export_render`) and how Cubase MCP minimizes UI blocking during heavy read/write workloads on large projects.

---

## Multi-Channel Stem Mixdown (`audio_export_render`)

`audio_export_render` exports individual channels, selections, or buses directly through Cubase's native channel export path—deduplicating channels and rendering sequentially without mutating track mute/solo states or clicking export dialog checkboxes.

```python
# Export named channels over an explicit musical range
audio_export_render(action="mixdown_start", channels=["Kick", "Snare"], start="1:1", end="9:1")

# Export tracks currently selected in the Cubase Project window
audio_export_render(action="mixdown_start", channels="selected", file_stem="Selection")

# Export all eligible channels (note: buses/outputs include downstream sums)
audio_export_render(action="mixdown_start", channels="all", file_stem="All")
```

### Print one file and keep the next request

Pass `channel_limit` with `channels` to choose a stopping point between stems. Leave it out for an uninterrupted sequence. This does not break up a single native render.

```python
page = client.call("audio_export_render", action="mixdown_start",
                   channels=["Kick", "Snare", "Bass"], channel_limit=1,
                   start="1:1", end="9:1", file_stem="Stems")
if page.get("status") == "page_completed":
    pending = page["remaining_args"]
    # When ready, call client.call("audio_export_render", **pending).
```

The returned arguments carry the project, range, output options and remaining channel IDs. On a partial result, read `results` and `target_paths`. A submitted file with an uncertain result needs separate inspection. `remaining_args` excludes it and any confirmed files. A command rejected before submission can still be in that list.

### Channel Resolution & Job Lifecycle
- `channels` accepts track/channel names, track IDs, mixer channel IDs, `"selected"`, or `"all"`. To bounce a single bus, pass `channel="Drum Bus"`.
- Multiple MIDI tracks routed to the same instrument output are consolidated into that output channel. Existing mute, solo, and routing states are respected.
- Inspect `results`, `completed_count`, `verified_count`, and `target_paths`. When an export job runs asynchronously, poll using `mixdown_poll` with the returned `job_id`. If interrupted, verify completed files first and resume using `remaining_args`.
- If a modal dialog, project switch, or ambiguous receipt occurs, check live host state before starting another render. Use `signal` to find digital silence and inspect WAV sample peak and tail level when available. A completed silent print can be intentional. A digital zero print gives a warning by default. `expect_sound=true` also pauses the sequence on unexpected silence. `expect_sound=false` marks silence as expected.

---

### Editing during a pass

- Pressing Play, stopping or jumping to another bar can give you back the transport during an ordered batch. The assistant can continue unrelated reads and edits. A newly detected recording transition, project switch or unresolved write is handled separately. A fresh explicit transport request can start a new pass.
- When printing needs a temporary Stop, the tool compares playback and mixer observations before resuming. Volume and pan may move to another automation value at Stop. Subsequent changes still count, including a change to that same fader. A late job poll never starts playback.
- If `playback_pause` is unconfirmed and `export_submitted=false`, check the transport. If `playback_resume` is unconfirmed after a completed file, the file still counts. Neither situation is a reason to resend the complete job.
- To read meters without automatic offline fallback, use `offline_fallback=false` and omit the audition options. `scope="range_loudness"` explicitly requests an offline measurement. Live meter availability depends on the channel.
- For markers, specify the marker track and identity if a position and a cycle share a label or a number. Use `markers_edit` to read the choices before locating an ambiguous target.

## Large-Project Responsiveness & Benchmarking

Cubase MCP separates **tool round-trip duration**, **Cubase UI/mouse stall time**, and **synchronous host rendering time** so interactive editing remains predictable as project size grows.

### Recommended Controlled Benchmark Protocol

| Step | What to Measure |
| --- | --- |
| Build a ~50-track project with folders, 4 MIDI parts, and 32 audio events; save a second copy with ~1,200 audio events using identical plugins, audio buffer size, and playback state | Isolate the impact of unrelated event count on latency and UI responsiveness |
| Run initial plugin load, preset switch on the same instance, read-by-ID, and read-by-name (repeat 3x) | Separate cold vs. warm runs; log elapsed time, longest UI freeze, plugin name, and foreground/background state |
| Modify an unrelated audio track's events and re-read overview/arrangement | Confirm counts, positions, and event mutes refresh cleanly; verify disambiguation when track names or selections change |
| Batch-duplicate 128 audio events and import a short WAV | Verify counts, mutes, track membership, bounds, and undo/redo integrity; read back before retrying on unknown outcomes |

> Record timings with a consistent clock (marking visual estimates explicitly), keep only one writing MCP client connected, and never attach private projects, audio, or raw logs to public issues.

---

## Implementation Entry Points

- **Scoped Track Tree** ([`native/src/project-track-tree.inc`](../native/src/project-track-tree.inc)): Traverses real indices and identities while skipping unrelated event names/types during parent lookup; never reuses stale cross-request pointers or selections.
- **Audio Batching & Arrangement Readback** ([`cubase_mcp/adapters/audio_event_ops.py`](../cubase_mcp/adapters/audio_event_ops.py), [`cubase_mcp/core/arrangement.py`](../cubase_mcp/core/arrangement.py), [`native/tests/audio_copy.cpp`](../native/tests/audio_copy.cpp)): Minimizes redundant traversal during batched copies and scoped reads.
- **Plugin Parameter Handling** ([`cubase_mcp/adapters/plugin_ops.py`](../cubase_mcp/adapters/plugin_ops.py)): Reduces redundant queries for known `plugin_id` targets while refreshing live parameter pages for name-based writes.
- **Mixdown Channel Resolution** ([`cubase_mcp/adapters/mixdown_channels.py`](../cubase_mcp/adapters/mixdown_channels.py), [`tests/test_d93_channels.py`](../tests/test_d93_channels.py)): Handles duplicate names, channel deduplication, mid-job interrupts, and selection changes.

See also [Large-Project Pagination](PAGING.md) and [Verification Matrix & Benchmarks](VALIDATION.md).
