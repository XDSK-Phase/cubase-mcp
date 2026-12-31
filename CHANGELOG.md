# Changelog

**English** · [简体中文](CHANGELOG.zh-CN.md) · [Upgrade and rollback](docs/UPGRADE-2.0.md) · [Test results](docs/VALIDATION.md)

All versions below target **Cubase Pro 15.0.30.287 on Windows x64**. For **Cubase Pro 16.0.5.174** (`0.10.1`), see [cubase16/CHANGELOG.md](cubase16/CHANGELOG.md). The table links to each GitHub release or early source preview. Headings link to the changes since the previous version. Dates use UTC.

| Version | Main change | `full` tools | Public bridge ID | Fixes |
| --- | --- | ---: | --- | ---: |
| [2.0.0][release-200] | Playback handoff, safer saves and resumable stem exports | 81 | `c503deea8bd70683` | [11](#fixes-200) |
| [1.3.1][release-131] | Shorter replies and parameter values in plug-in units | 81 | `580fc50bdfcf5aca` | [5](#fixes-131) |
| [1.3.0][release-130] | Edit synth patches and Kontakt 8 racks | 81 | `186d9d44222d88f8` | [3](#fixes-130) |
| [1.2.0][source-120] | Page through audio events and capture a phrase | 79 | `689a4d1f3a9c95d3` | [3](#fixes-120) |
| [1.1.0][source-110] | Export selected channels and copy audio events in batches | 79 | `2fc1a94e68ecb847` | [2](#fixes-110) |
| [1.0.0][source-100] | First source preview with live and offline tools | 79 | `f8be42bfab35e0c0` | — |

Select a fix count to open a version’s table. Copy a `FIX-` link to share one entry. These IDs are local to this project and separate from GitHub issues. Each entry appears under the first public version listed here that includes the fix.

Evidence links point to the tests, code or records for that version. Live checks distinguish development, candidate and release builds. Offline tests and mock captures run without Cubase.

## [Unreleased]

### Fixed

- [Corrected the benchmark labels][correction] in the validation guide. The median gain-edit time of 525.5 → 189.5 ms was measured on **five events**. The 1,196-event gain and mute check was a separate run.

## [2.0.0] - 2026-12-26

**For live control, upgrade the Python client and rebuild the native bridge together.** [Upgrade instructions](docs/UPGRADE-2.0.md)

<a name="fixes-200"></a>

### Fixed

| ID | Trigger and symptom | Corrected behavior | Evidence |
| --- | --- | --- | --- |
| <a name="fix-014"></a>[FIX-014](#fix-014) | **A saved project could become unreadable.** This occurred after importing a second WAV, undoing that import, moving the first event and saving. | Fixed the import undo path. The test project reopened with only the first event remaining. | [Live candidate][proof-014] |
| <a name="fix-015"></a>[FIX-015](#fix-015) | **Unsaved edits could be lost.** Saving a copy could clear the original project's modified flag and suppress the close prompt. | Saving a copy preserves pending edits on the original. Check `modified` for unsaved changes. A null value means unknown. | [Live candidate][proof-015] |
| <a name="fix-016"></a>[FIX-016](#fix-016) | The 1.3.0 and 1.3.1 bridges returned pre-roll and post-roll durations as Punch In and Out positions. | The 2.0 bridge reads the punch positions separately. A client-only upgrade flags the two legacy bridges with `punch_warning`. | [Reply replay][proof-016] |
| <a name="fix-017"></a>[FIX-017](#fix-017) | After a manual start or seek, a queued Stop could interrupt playback or block unrelated edits. | Skip stale transport commands on a detected handoff. Independent reads, CC edits and fader changes can continue. | [Live candidate][proof-017] · [Offline test][proof-017b] |
| <a name="fix-018"></a>[FIX-018](#fix-018) | A refusal on a later page could obscure earlier deletions in a batch of audio events. | Separate deleted, unresolved and unsent targets. In the live check, 55 were deleted, 75 were never sent and the intervening move survived. | [Live release build][proof-018] · [Offline test][proof-018b] |
| <a name="fix-019"></a>[FIX-019](#fix-019) | Stopping playback for export could make an automation read look like a manual mixer edit. | Record automation changes at Stop separately. A later move of the same fader still counts as a new edit. | [Offline test][proof-019] |
| <a name="fix-020"></a>[FIX-020](#fix-020) | A missing resume reply could make a finished WAV look like a failed export. | Keep the file status as `completed` and report the resume status and request ID in `playback_resume`. The file is not rendered again. | [Offline test][proof-020] |
| <a name="fix-021"></a>[FIX-021](#fix-021) | Track removal could still suggest two undos after Cubase folded both edits into one history entry. | Base the undo hint on the final history entry. `pre_fold_undo_steps` retains the count before grouping. | [Offline test][proof-021] |
| <a name="fix-022"></a>[FIX-022](#fix-022) | A move rejected after the insert order changed left callers unsure whether the move was submitted. | Report `not_submitted` when confirmed. In the ten-slot check, a stale order was rejected and a later fader edit still worked. | [Live release build][proof-022] · [Offline test][proof-022b] |
| <a name="fix-023"></a>[FIX-023](#fix-023) | Duplicate IDs blocked unrelated parameters (see [FIX-002](#fix-002)). An incomplete list after a preset change could also affect later lookups. | Flag duplicate IDs and keep distinct parameters editable. Do not cache incomplete lists, so a later read can recover missing entries. | [Offline test][proof-023] |
| <a name="fix-024"></a>[FIX-024](#fix-024) | Switching projects while a UI edit was queued could redirect it to another project. | Supported edits check the project when queued and at dispatch. Reject a changed project and never repeat a dispatched edit after a lost reply. | [Offline test][proof-024] |

### Changed

- `automation_edit` returns changed points by default. Use `receipt="full"` for the whole lane. A batch can now change each point's time, value and supported curve shape by ID.
- `project_history` separates project and MixConsole history. [Receipt diagnostics](docs/RECEIPTS.md) help identify which steps completed after a partial batch or a lost reply.

### Added

- `project_overview(brief=true)` skips the mixer and insert inventory. Page through MIDI notes and controllers, and use `track` or `part_at` to distinguish parts with the same name.
- `channel_limit` lets a [stem export](docs/INTERACTION.md) pause between files. Continue with `remaining_args`. A render already in progress can still block the window.
- Edit gain and mute on supported events inside Audio Parts.
- For supported insert moves, pass the returned `restore_order` to `plugin_slot_control` to reverse that move while the rack still matches.
- [Track-free synth editing][init] landed after 1.3.1. Use `source="init"` to start from a fresh plug-in instance and `against="init"` to compare variants in [PatchDesk](docs/SYNTH.md).

## [1.3.1] - 2026-12-17

### Added

- For MIDI additions and `cubase_batch`, request `receipt="ids"` or `"summary"`. Later steps can still reference the complete results.
- Address send automation with `send_number` from 1 to 8, matching the Cubase mixer.
- Enter scientific pitch names such as `sci:C4` and musical durations such as `1/8T`. Use `project_save(mode="save")` to save in place. The default remains a copy.

<a name="fixes-131"></a>

### Fixed

| ID | Trigger and symptom | Corrected behavior | Evidence |
| --- | --- | --- | --- |
| <a name="fix-009"></a>[FIX-009](#fix-009) | On a fresh installation, creating the first project could fail when no blank template was available. | Look for a dedicated template and allow a fallback from an idle Hub. Recent songs are excluded. | [Source][proof-009] · [Offline test][proof-009b] |
| <a name="fix-010"></a>[FIX-010](#fix-010) | A Serum 2.0.20 plan accepted a raw ENV 1 Sustain value of `14` that did not survive reload as intended. | Plans report range and units. Use `"-19 dB"` for ENV 1 or `{"display":"14%"}` for ENV 2–4. An explicit file edit can retain the raw value with a warning. | [Isolated plug-in][proof-010] · [Offline test][proof-010b] |
| <a name="fix-011"></a>[FIX-011](#fix-011) | A multiplier such as `display="0.65 X"` could be rejected as a relative adjustment. | Starting at 1.50×, the display value targets 0.65×. With `factor=0.65` the target is 0.975×. | [Dev build][proof-011] · [Offline test][proof-011b] |
| <a name="fix-012"></a>[FIX-012](#fix-012) | An FX return could reject a valid track ID and palette index. | With the updated bridge, target one return by ID. A second return with the same name and the parent folder retain their colors. | [Dev build][proof-012] |
| <a name="fix-013"></a>[FIX-013](#fix-013) | `mixer_edit` accepted `pan` but `mixer_read` rejected the same field. | Use the same name for both calls. The existing `pan_normalized` field and 0–1 scale still work. | [Offline test][proof-013] |

## [1.3.0] - 2026-12-17

### Added

- [`synth_patch`](docs/SYNTH.md) inspects, edits and compares patches for Serum 2, Vital, Phase Plant, Spire and NEXUS. The optional synth host supports isolated reload checks and auditions.
- [`kontakt_rack`](docs/UPGRADE-1.3.md) loads Kontakt 8 instruments, snapshots and multis, inspects controls and edits internal MIDI routing across selected racks.
- The optional [Cubase Listen extension](extensions/codex-listen/README.md) can pin a phrase and level-match two takes for A/B comparison.

### Changed

- The bridge yields during interactive drags and limits detailed audio reads to the requested events.

<a name="fixes-130"></a>

### Fixed

| ID | Trigger and symptom | Corrected behavior | Evidence |
| --- | --- | --- | --- |
| <a name="fix-006"></a>[FIX-006](#fix-006) | When requesting audio directly, a failure on the second listening pass discarded the first completed clip. | Return `incomplete` with any valid clips and identify them in `delivered_indexes` without replaying the passes. | [Mock capture][proof-006] |
| <a name="fix-007"></a>[FIX-007](#fix-007) | Replacing a plug-in after a slot lookup could redirect a pending removal to its replacement. | When `plugin_remove` receives `expected_plugin_id`, the bridge checks the current instance before removal and leaves a replacement in place. | [Source][proof-007] · [Contract][proof-007b] |
| <a name="fix-008"></a>[FIX-008](#fix-008) | Switching projects during an audio detail read could mix data from different projects. | Check project identity on individual results and reject inconsistent or incomplete batches. | [Offline test][proof-008] |

## [1.2.0] - 2026-12-14

### Added

- The optional listening extension can capture a specified phrase by range, even when the Play reply arrives late.

### Changed

- `arrangement_read` now fetches event bounds and event mute states by page. It accepts a `limit` above 128 and returns `next_offset` for the next page.
- Moved reply archiving off the foreground path and reduced the work needed to play or locate.

<a name="fixes-120"></a>

### Fixed

| ID | Trigger and symptom | Corrected behavior | Evidence |
| --- | --- | --- | --- |
| <a name="fix-003"></a>[FIX-003](#fix-003) | A batch of 512 audio copies could exceed the message limit when timestamps were long. | Split by encoded size as well as count. The 1,168-position test kept all positions in order across groups of 512, 503 and 153. | [Offline test][proof-003] |
| <a name="fix-004"></a>[FIX-004](#fix-004) | Reading an event again in the same batch after a move could return its previous start time. | Read the latest start by event ID. When an event’s `muted` flag is missing, report it as unknown without inheriting track mute. | [Offline test][proof-004] |
| <a name="fix-005"></a>[FIX-005](#fix-005) | When Play replied late, taking the latest audio could miss the start of the requested phrase. | Retrieve captured audio by the requested range, even if the samples arrived before the Play reply. | [Mock capture][proof-005] |

## [1.1.0] - 2026-12-14

### Added

- Export named, selected or all eligible channels through Cubase's native channel export. The tool leaves Mute and Solo settings untouched. Existing routing still affects the audio.

### Changed

- Narrowed track reads during plug-in operations and batched audio event copies to reduce repeated scans of large projects.
- Parameter reads now check plug-in identity across pages to detect a replacement during a read.

<a name="fixes-110"></a>

### Fixed

| ID | Trigger and symptom | Corrected behavior | Evidence |
| --- | --- | --- | --- |
| <a name="fix-001"></a>[FIX-001](#fix-001) | A read failed after copying audio events, leaving the caller unsure which copies existed. | Keep the reported event IDs, flag the unresolved result and do not repeat the copy. | [Offline test][proof-001] |
| <a name="fix-002"></a>[FIX-002](#fix-002) | A plug-in changed its parameter count or repeated an ID between pages. | 1.1.0 rejected inconsistent pages. See [FIX-023](#fix-023) for the 2.0.0 handling of duplicate IDs. | [Offline test][proof-002] |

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

[proof-014]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/docs/VALIDATION.md?plain=1#L21
[proof-015]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/docs/VALIDATION.md?plain=1#L21
[proof-016]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/docs/VALIDATION.md?plain=1#L23
[proof-017]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/docs/VALIDATION.md?plain=1#L25
[proof-017b]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_collaboration_transport.py#L23
[proof-018]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/docs/VALIDATION.md?plain=1#L22
[proof-018b]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_partial_audio_delete.py#L49
[proof-019]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_export_handoff.py#L51
[proof-020]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_export_handoff.py#L90
[proof-021]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_removal_receipt.py#L42
[proof-022]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/docs/VALIDATION.md?plain=1#L24
[proof-022b]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_rack_recovery.py#L66
[proof-023]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_controller_tables.py#L87
[proof-024]: https://github.com/XDSK-Phase/cubase-mcp/blob/v2.0.0/tests/test_bound_ui_edits.py#L251
[proof-009]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/cubase_mcp/adapters/empty_project.py#L173
[proof-009b]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/tests/test_project_bootstrap.py#L48
[proof-010]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/docs/VALIDATION.md?plain=1#L5
[proof-010b]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/tests/test_env155.py#L33
[proof-011]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/docs/VALIDATION.md?plain=1#L5
[proof-011b]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/tests/test_units155.py#L14
[proof-012]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/docs/VALIDATION.md?plain=1#L5
[proof-013]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.1/tests/test_reports155.py#L102
[proof-006]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.0/extensions/codex-listen/tests/test_phrase.py#L289
[proof-007]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.0/cubase_mcp/core/target_guard.py#L3
[proof-007b]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.0/docs/UPGRADE-1.3.md?plain=1#L14
[proof-008]: https://github.com/XDSK-Phase/cubase-mcp/blob/v1.3.0/tests/test_arrangement_detail.py#L155
[proof-003]: https://github.com/XDSK-Phase/cubase-mcp/blob/25a37420036a82eeed854ee216e870d64d874fe7/tests/test_d95_duplicate_wire.py#L52
[proof-004]: https://github.com/XDSK-Phase/cubase-mcp/blob/25a37420036a82eeed854ee216e870d64d874fe7/tests/test_d99_audio_bounds.py#L129
[proof-005]: https://github.com/XDSK-Phase/cubase-mcp/blob/25a37420036a82eeed854ee216e870d64d874fe7/extensions/codex-listen/tests/test_phrase.py#L254
[proof-001]: https://github.com/XDSK-Phase/cubase-mcp/blob/e396090da9db6bf2f4ba4cfa81e9919ff037584d/tests/test_d92_audio_batch.py#L311
[proof-002]: https://github.com/XDSK-Phase/cubase-mcp/blob/e396090da9db6bf2f4ba4cfa81e9919ff037584d/tests/test_d94_interaction.py#L304
