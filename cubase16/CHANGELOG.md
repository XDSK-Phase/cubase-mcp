# Cubase 16 MCP Changelog

**English** · [简体中文](CHANGELOG.zh-CN.md) · [Quick start](QUICKSTART.md) · [Coverage](COVERAGE.md) · [Cubase 15 Changelog](../CHANGELOG.md)

All releases below target **Cubase Pro 16.0.5.174 on Windows x64**. Build the matching native bridge (`CodexMultiBridge16.dll`) from the same source tree.

| Version | Main change | `full` tools | Public bridge ID |
| --- | --- | ---: | --- |
| **0.10.1** | Native Track Presets save/load, Expression Map project import/assign, Arranger chain in-place repeats, articulated Note Expression fix, close & glue reliability, UX polish | 83 | `7ef89d3d494ad27d` |
| [0.10.0](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v0.10) | First Cubase 16 source release alongside Cubase 15 | 83 | `3c6be859ddf4a425` |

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
