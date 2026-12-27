# Changelog

**English** · [简体中文](CHANGELOG.zh-CN.md) · [Upgrade and rollback](docs/UPGRADE-2.0.md) · [Test results](docs/VALIDATION.md)

All versions below target **Cubase Pro 15.0.30.287 on Windows x64**. The table links to each GitHub release or early source preview. Headings link to the changes since the previous version. Dates use UTC.

| Version | Main change | `full` tools | Public bridge ID |
| --- | --- | ---: | --- |
| [2.0.0][release-200] | Playback handoff, safer saves and resumable stem exports | 81 | `c503deea8bd70683` |
| [1.3.1][release-131] | Shorter replies and parameter values in plug-in units | 81 | `580fc50bdfcf5aca` |
| [1.3.0][release-130] | Edit synth patches and Kontakt 8 racks | 81 | `186d9d44222d88f8` |
| [1.2.0][source-120] | Page through audio events and capture a phrase | 79 | `689a4d1f3a9c95d3` |
| [1.1.0][source-110] | Export selected channels and copy audio events in batches | 79 | `2fc1a94e68ecb847` |
| [1.0.0][source-100] | First source preview with live and offline tools | 79 | `f8be42bfab35e0c0` |

## [Unreleased]

### Fixed

- [Corrected the benchmark labels][correction] in the validation guide. The median gain-edit time of 525.5 → 189.5 ms was measured on **five events**. The 1,196-event gain and mute check was a separate run.

## [2.0.0] - 2026-12-26

**For live control, upgrade the Python client and rebuild the native bridge together.** The 1.3.x bridges can report pre-roll and post-roll durations as Punch In and Out. The 2.0 client flags those results with `punch_warning`. [Upgrade instructions](docs/UPGRADE-2.0.md)

### Fixed

- Undoing a WAV import, moving another event and saving could leave the project unreadable. The test project now reopens with only the intended event.
- Saving a copy preserves the original project's unsaved changes flag. Check `modified` to distinguish pending edits from an existing file path.

### Changed

- When the tool detects that you pressed Play, stopped or moved the cursor during a batch, it skips stale transport commands. Independent note and fader edits can continue.
- `automation_edit` returns changed points by default. Use `receipt="full"` for the whole lane. A batch can now change each point's time, value and supported curve shape by ID.
- `project_history` separates project and MixConsole history. [Receipt diagnostics](docs/RECEIPTS.md) help identify which steps completed after a partial batch or a lost reply.

### Added

- `project_overview(brief=true)` skips the mixer and insert inventory. Page through MIDI notes and controllers, and use `track` or `part_at` to distinguish parts with the same name.
- `channel_limit` lets a [stem export](docs/INTERACTION.md) pause between files. Continue with `remaining_args`. A render already in progress can still block the window.
- Edit gain and mute on supported events inside Audio Parts. If a batch deletion stops early, the result lists the events already deleted and those never submitted.
- For supported insert moves, pass the returned `restore_order` to `plugin_slot_control` to reverse that move while the rack still matches.
- [Track-free synth editing][init] landed after 1.3.1. Use `source="init"` to start from a fresh plug-in instance and `against="init"` to compare variants in [PatchDesk](docs/SYNTH.md).

## [1.3.1] - 2026-12-17

### Added

- For MIDI additions and `cubase_batch`, request `receipt="ids"` or `"summary"`. Later steps can still reference the complete results.
- Set and read FX return colors directly. Use `pan` for both mixer reads and writes, and `send_number` from 1 to 8 for send automation.
- Enter scientific pitch names such as `sci:C4` and musical durations such as `1/8T`. Use `project_save(mode="save")` to save in place. The default remains a copy.

### Fixed

- Serum 2.0.20 previews and edits now distinguish ENV 1 Sustain in dB from ENV 2–4 Sustain in percent. An absolute value such as `display="0.65 X"` is distinct from relative scaling with `factor`.
- Added a fallback for creating a blank project from an idle Hub on first use.

## [1.3.0] - 2026-12-17

### Added

- [`synth_patch`](docs/SYNTH.md) inspects, edits and compares patches for Serum 2, Vital, Phase Plant, Spire and NEXUS. The optional synth host supports isolated reload checks and auditions.
- [`kontakt_rack`](docs/UPGRADE-1.3.md) loads Kontakt 8 instruments, snapshots and multis, inspects controls and edits internal MIDI routing across selected racks.
- The optional [Cubase Listen extension](extensions/codex-listen/README.md) can pin a phrase and level-match two takes for A/B comparison.

### Changed

- `plugin_remove` accepts `expected_plugin_id` to guard against a slot changing hands. The bridge yields during interactive drags and limits detailed audio reads to the requested events.

## [1.2.0] - 2026-12-14

### Added

- The optional listening extension can capture a specified phrase by range, even when the Play reply arrives late.

### Changed

- `arrangement_read` now fetches event bounds and event mute states by page. It accepts a `limit` above 128 and returns `next_offset` for the next page.
- Moved reply archiving off the foreground path and reduced the work needed to play or locate.

## [1.1.0] - 2026-12-14

### Added

- Export named, selected or all eligible channels through Cubase's native channel export. The tool leaves Mute and Solo settings untouched. Existing routing still affects the audio.

### Changed

- Narrowed track reads during plug-in operations and batched audio event copies to reduce repeated scans of large projects.
- Parameter reads now check plug-in identity across pages to detect a replacement during a read.

## [1.0.0] - 2026-12-14

### Added

- First source preview with a Python stdio server, a native Windows bridge and an optional listening extension. The `full` profile included project, track, MIDI, audio, plug-in, automation and mixdown tools.
- Offline tools for inspecting, splitting and merging Standard MIDI Files, plus Windows build and host compatibility checks.

---

This log follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Versions 1.0.0–1.2.0 use the package version and commit date from each source preview. From 1.3.0 onward, dates are GitHub publication dates.

[Unreleased]: https://github.com/XDSK-Phase/cubase-mcp/compare/v2.0.0...main
[2.0.0]: https://github.com/XDSK-Phase/cubase-mcp/compare/v1.3.1...v2.0.0
[1.3.1]: https://github.com/XDSK-Phase/cubase-mcp/compare/v1.3.0...v1.3.1
[1.3.0]: https://github.com/XDSK-Phase/cubase-mcp/compare/25a37420036a82eeed854ee216e870d64d874fe7...v1.3.0
[1.2.0]: https://github.com/XDSK-Phase/cubase-mcp/compare/e396090da9db6bf2f4ba4cfa81e9919ff037584d...25a37420036a82eeed854ee216e870d64d874fe7
[1.1.0]: https://github.com/XDSK-Phase/cubase-mcp/compare/436fd88758e30e19968c0500280217e456d7a0b6...e396090da9db6bf2f4ba4cfa81e9919ff037584d
[1.0.0]: https://github.com/XDSK-Phase/cubase-mcp/commit/436fd88758e30e19968c0500280217e456d7a0b6
[release-200]: https://github.com/XDSK-Phase/cubase-mcp/releases/tag/v2.0.0
[release-131]: https://github.com/XDSK-Phase/cubase-mcp/releases/tag/v1.3.1
[release-130]: https://github.com/XDSK-Phase/cubase-mcp/releases/tag/v1.3.0
[source-120]: https://github.com/XDSK-Phase/cubase-mcp/tree/25a37420036a82eeed854ee216e870d64d874fe7
[source-110]: https://github.com/XDSK-Phase/cubase-mcp/tree/e396090da9db6bf2f4ba4cfa81e9919ff037584d
[source-100]: https://github.com/XDSK-Phase/cubase-mcp/tree/436fd88758e30e19968c0500280217e456d7a0b6
[init]: https://github.com/XDSK-Phase/cubase-mcp/commit/ea06ba0ed47e817fa8bbd3247ac80881db9b986e
[correction]: https://github.com/XDSK-Phase/cubase-mcp/commit/63a68aed0571a4476b9d227bf8360e56ea955892
