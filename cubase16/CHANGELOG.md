# Cubase 16 MCP Changelog

**English** · [简体中文](CHANGELOG.zh-CN.md) · [Quick start](QUICKSTART.md) · [Coverage](COVERAGE.md) · [Cubase 15 Changelog](../CHANGELOG.md)

All releases below target **Cubase Pro 16.0.5.174 on Windows x64**. Build the matching native bridge (`CodexMultiBridge16.dll`) from the same source tree.

| Version | Main change | `full` tools | Public bridge ID |
| --- | --- | ---: | --- |
| **1.1.0** | Key Editor note selection highlighting, full Transpose/Length/Scale Assistant Inspector preferences, dual-edge Strum contour & spread, MIDI cleanup/trim/nudge, audio volume curves & Channel Strip automation | 84 | `8616039c55412bf4` |
| [1.0.0](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v1.0.0) | Native Part copies, sample replacement, 12 modulator types, notes with CC on empty tracks, Strum strength and WAV loudness | 84 | `0faf5f148a65993d` |
| [0.10.3](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v0.10.3) | Tempo mode switching, WAV excerpts, MIDI export feedback, crossfades on pitched audio and returning to the previous project | 83 | `5ff8989da003d8b3` |
| [0.10.1](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v0.10.1) | Native Track Presets save/load, Expression Map project import/assign, Arranger chain in-place repeats, articulated Note Expression fix, close & glue reliability, UX polish | 83 | `7ef89d3d494ad27d` |
| [0.10.0](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v0.10) | First Cubase 16 source release alongside Cubase 15 | 83 | `3c6be859ddf4a425` |

## [1.1.0] - 2027-01-02

**Upgrade both the Python client (`1.1.0`) and rebuild `CodexMultiBridge16.dll` (`build_id = 8616039c55412bf4`) together.**

### Key Editor note selection & Inspector preferences

- **Real Key Editor note selection (`project_select`)**: Select and highlight MIDI notes natively inside the open Key Editor using `note_ids` and `note_action` (`replace`, `add`, `remove`, `toggle`, `clear`, `all`, `invert`) with optional `part`, `add=true`, and `project_id`. Preserves undo history (`history_unchanged=true`), supports fully qualified note IDs, refuses cleanly when no matching Key Editor is open, and feeds live Inspector operations such as `native_strum_settings`.
- **Extended Transpose Inspector (`midi_transform_notes(action="native_transpose_settings")`)**: Reads and edits all nine Key Editor Transpose preferences without mutating notes or creating undo steps: `semitones`, `use_range`, `use_scale_correction`, `top_note`, `bottom_note`, `key_note` (`0..11` or `C..B`), `scale_number`, `old_ref_key_note`, and `old_scale_number`, plus live `scale_count`. Orders range updates safely when shifting up or down and refuses inverted bounds pre-write.
- **Length Inspector (`midi_transform_notes(action="native_length_settings")`)**: Reads `legato_mode`, `legato_sliding`, and `overlap`, and toggles `legato_mode` cleanly (`history_unchanged=true`). `legato_sliding` and `overlap` remain strictly read-only because writing them in Cubase triggers note-length mutations.
- **Scale Assistant Inspector (`midi_transform_notes(action="native_scale_settings")`)**: Reads and edits Key Editor Scale Assistant preferences without quantizing notes: `root_key` (`0..11` or `C..B`), `scale_number`, `show_scale_guides`, `snap_pitch_editing`, `snap_live_input`, `use_chord_track` (requires a Chord Track with events), and `chord_track_mode` (`0..2`), plus derived read-only `active` and `scale_count`.

### MIDI, Strum, audio & Channel Strip automation

- **Dual-edge Strum Inspector & headless transforms (`midi_transform_notes`)**: Native Key Editor Strum now controls independent `start_enabled`/`end_enabled` switches, `start_slope_pct`/`end_slope_pct`, `target_position_pct`, `keep_end`, and `max_spread` without UI automation; headless `strum` works directly by passing the `note_ids` returned by `midi_read_notes` as `event_ids` even with the editor closed.
- **MIDI note editing** uses `delete_identical_notes` for exact duplicates and `trim_overlaps_same_pitch` or `trim_overlaps_by_onset` for overlapping notes. Use `event_ids` to target particular notes for trimming, nudging and length quantization.
- **Audio event volume curves & Channel Strip automation**: Preserves per-event audio volume curve envelopes across native copy and split operations, and extends automation reads/writes to Channel Strip and instrument/plug-in parameter lanes.

### Verification summary

- **Native static gates**: Passed all five gates (`raw-memory` 905 files, `GrowIdIndex`, `stack-bounds`, `frames16` 0 violations, `inert16` 0 violations).
- **Offline unit tests**: 72 / 72 Python tests + 11,130 C++ note-selection planning/mask cases passed.
- **Cubase Pro 16.0.5.174 live results** (`8616039c55412bf4`). The five suites covered all seven Key Editor selection modes and Strum selection readback, Transpose range changes, Length preferences, Scale Assistant with chord events, and a dual-edge Strum preview. All seven selection modes reported `history_unchanged=true`. The five pitches and note count were unchanged at the inspector checkpoints. The preview did not commit timing changes.

## [1.0.0] - 2027-01-02

### Arrangement and audio

- `project_copy_paste` copies project items by ID and pastes them repeatedly or onto another track. `part_duplicate` now uses native whole-Part copying by default, including sustain and Note Expression. Excluding controllers explicitly still reconstructs the filtered events.
- `audio_event_edit(action="replace_clip")` swaps one event, a chosen list, or occurrences of the same Pool clip. Different hits can receive different WAVs. Short sources may shorten events. Shared Part children change in all linked occurrences.
- `midi_add_notes` can include CC. An empty track can receive a Part sized to the requested span. Standalone CC, bend and pressure writes can also resolve by track. Editing fully qualified note IDs from one Part does not require an editor.
- `native_strum_settings` changes start and end strength in the Key Editor. Eight selected notes across two Parts changed together and reverted in one Undo. Use the separate editor window for this operation. The end section must be enabled there.

### Modulation, patches and delivery

- Load 12 modulator types, edit Shaper curves, ModScripter text and Step values. Route MIDI, connect multiple targets, reorder slots and copy settings. Fix an unnecessary wait after immediate connection publication. Custom names, every target and arbitrary script execution have not been verified.
- Adjust published Kontakt panel controls and request concise panel summaries. Preset results now clarify how tracks join to mixer channels. A Sound Slot label may differ from an available articulation.
- Prepare the loudness meter on first use. Add `measure_loudness=true` to measure completed WAVs directly. Select audio events by ID, request specific MIDI and plug-in columns, and distinguish arrangement and project modification flags.
- Correct the Windows virtual-environment launch path for the dedicated Codex listener. Opt in to receive sample, verified WAV and patch audition audio, including explicit batch replies. Standard clients keep listening disabled. Reconnect existing sessions as described in the [quick start](QUICKSTART.md).

Five production tests rated 79 tools. A separate project check brought coverage to 84 standard tools, with 363 recorded calls including batch steps. Mean experience score by tool was 9.32/10. Results span the release candidates. Functional coverage is tracked separately.

## [0.10.3] - 2027-01-01

> In 0.10.3, `part_duplicate` rebuilds the note list and can leave out Note Expression. For a complete copy next to the original, use `part_edit` with `duplicate_shared`, then `to_real_copy` on the returned `result_part_id`.

Update the client and rebuild the bridge together. The bridge ID is `5ff8989da003d8b3`. This public update includes fixes from the local 0.10.2 build.

- Select fixed BPM or the tempo track with `tempo_edit(action="set_mode", mode="fixed")` or `mode="track"`. Batch the switch and BPM edit together. `transport_read` reports the mode when observed.
- Audio events with pitch and stretch settings can crossfade without losing those values. Refusals identify which condition failed. To remove a crossfade, select just that pair. Single and repeated copies both return `new_event_ids`.
- See WAV duration, sample rate, channels and bit depth in `media_search`. Audition a clip with `media_preview` and optional `start_seconds`, `duration_seconds` and `gain_db`. The file and system volume stay untouched.
- Export tracks containing Cubase articulations with `midi_file_io(action="export_tracks")`. Check `smf_transfer` for omitted data and tick rounding. Keep the CPR for articulations, per-note expression and curve shapes. Use `smf_file_exchange(action="inspect", source_path=...)` for bend, tempo and meter details.
- Request a compact MIDI route list with `midi_routing_read(detail="summary")`. Audio routing reads and writes accept either `channel` or `target`. Sidechain results summarize the send and receiver. Synth receipts distinguish a saved file from a track write.
- `project_close(return_to_previous=true)` can return to the previously active project after closing another one or declining to discard changes. Default behavior is unchanged. Zoom command results and visible ruler checks are separate.
- Also includes fixes for shared copies after range selection, localized preset routing, sidechain shorthand, empty arguments, stem queue reporting and Vital parameter names.

The five usability rounds exercised all 83 tools. See [operation coverage](COVERAGE.md) for the cumulative results by action.

## [0.10.1] - 2026-12-31

**Upgrade both the Python client (`0.10.1`) and rebuild `CodexMultiBridge16.dll` (`build_id = 7ef89d3d494ad27d`) together.**

### Added

- **Native Track Presets (`track_preset`)**: Headless native `.trackpreset` file loading (`action="load"`) and native single/multi-track `.trackpreset` saving (`action="save"`), consistent across direct calls, `--background-only`, and `cubase_batch`. Duplicate-named instances restore independent internal group outputs cleanly (`restore_outputs=true`).
- **Native Expression Map Pool & Track Assignment (`expression_map`)**: Import `.expressionmap` files directly into the active project pool (`action="import_project"`) and assign, replace, or unassign maps on single, multiple, or `@selected` MIDI/instrument tracks (`action="assign"`).
- **Arranger Chain In-Place Repeat Edits (`markers_edit`)**: Edit existing Arranger chain entry repeat counts in place by `entry_id` (or `{chain_id, entry, section_id, repeats}`) with native single-step Undo.
- **Stop Remaining Queued Stems (`audio_export_render`)**: Stop remaining queued stem exports safely after the current file completes via `status_token` / `stop_remaining_args`.

### Fixed

- **Note Expression on articulated MIDI Parts (`note_expression_edit`)**: Fixed `event_class_without_pinned_tick_layout` refusal when initializing, adding parameters, or editing Note Expression points on MIDI Parts containing continuous directions (`MScoreEvent`, e.g. `Arco`) or lyrics. Existing articulations, directions, and other notes remain intact.
- **Project close transient window race (`project_close`)**: Handled transient `registry_changed_during_window_read` and `probe_requires_serving_thread_to_own_a_visible_host_window` during close polling across both single-project and multi-project sessions without replaying close, while preserving unsaved-project protection.
- **Mixed-selection Part glue (`parts_glue`)**: Cleared selected position/cycle markers cleanly in a single call with one-step Undo (no manual empty-space click required) and clearer error wording for unrecognized non-clip objects.
- **Track-creation undo history ownership (`project_history`)**: Recorded native history witness on `undo_edit(scope="track_creation")` so `project_history(request_id=...)` truthfully reports `position="redo"` and `state_summary="undone_redoable_now"` instead of `unverified_owner`.
- **Chinese/non-ASCII Cubase `.trackpreset` preview (`track_preset`)**: Added bounded HTML4 named-entity fallback (preserving strict DTD rejection) when Cubase writes legacy HTML entities in `.trackpreset` XML, unblocking `preview`, `inspect`, and automatic `restore_outputs`.
- **Immediate Send destination readback (`mixer_read`)**: Resolved newly assigned Send destinations immediately after `routing_set` even before Cubase refreshes menu checkmarks.
- **Expression Map partial-batch & pre-pool accounting (`expression_map`)**: Guarded `import_project` `added_maps` when pre-import pool state cannot be confirmed; preserved completed/busy/not-run rows and truthful null history fields when an `assign` batch stops mid-way.
- **Clean host process exit tracking**: Improved process exit observation without disturbing normal timeout or archived receipts.

### Changed (UX & Readability)

- **`track_organize(read_color)`**: Distinguishes `track_override`, `inherited_from_folder` (with parent folder ID/name/index), `ancestor_unverified`, and `cubase_default`, and includes `track_name` per row. `show_used_automation` / `collapse_automation` return `status="no_change"` when `changed_count == 0`.
- **`note_expression_read`**: Exposes top-level `parameter_id` on value points and a dedicated `value_points` array (excluding container nodes) plus `value_point_summary`.
- **`midi_routing_read` & `routing_read`**: Added a concise top-level `summary` (including decoded port names) and trimmed internal hex noise; `routing_read` promotes `send_state` and omits raw `native_menu`.
- **`mixer_meters_read`**: Explicitly distinguishes uninitialized master loudness (`meter_initialized: false, silent: null`) from silence and gives an actionable 3-mode hint on invalid scope + playback combinations.
- **`arrangement_read`, `project_select`, `project_view_range`, `cubase_command`**: Filtered expected non-clip Chord/Tempo/Signature tracks from `children_unavailable`; added explicit `selection_verified`, `visible_range_verified`, and `checked_scopes` notes so dispatch-only actions are never mistaken for verified readback.

### Verification Summary

- Baseline 356-operation table (with 4 ledger corrections applied): **334 / 356** blind-passed + **10 / 356** maintainer-verified (**344 / 356 = 96.6%**); remaining 12 transparently split into UI-dependent (5), conditional/untriggered (6), and unsupported on Cubase 16 (1).
- New Phase-1 native capabilities (deduplicated): **7 / 7** verified live (3 blind + 4 maintainer checks).
- Round 10 fresh API blind test (`gpt-6.3-astra`, 4 independent roles): 64 / 83 tools invoked, 63 / 83 rated, **8.67 / 10** mean (see [COVERAGE.md](COVERAGE.md) and the release CSV/HTML attachments).
