# Connect your assistant to Cubase 16

[简体中文](QUICKSTART.zh-CN.md) · [16 client guide](README.md) · [Installation and recovery](native/INSTALL.md) · [Repository](../README.md)

**Client 1.1.0 targets Cubase Pro 16.0.5.174 on Windows x64.** You need your own licensed installation of that build. This source release includes the Python client and native bridge source. You build the bridge locally. See the [notice](../NOTICE.md) and [credits](../CONTRIBUTORS.md).

A first request can be as simple as “Find both Sampler Tracks named Atlas. Tell me which sample each uses, its start and end, and the pitch envelope settings. Leave playback and the project untouched.” The assistant can read both inventories together, then use the channel IDs to distinguish the two instruments.

The bridge ID is `8616039c55412bf4`. Build the bridge and install the client from the same [1.1.0 release](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v1.1.0).

## 1. Install the Python client

Keep the repository's root package for Cubase 15. The 16 package lives in `cubase16/`. Both import `cubase_mcp`, so give each its own virtual environment and MCP service name. Use a fresh environment for an upgrade and keep the previous one for rollback.

Start in `cubase16/` in PowerShell. The package requires Python 3.12 or later. The reference installation used **64-bit Python 3.14**. Run each command separately and stop if it fails.

```powershell
py -3.14 -m venv .venv16
$python = (Resolve-Path -LiteralPath .\.venv16\Scripts\python.exe).Path
& $python -m pip install -c .\constraints-tested.txt .
& $python -m pip check
& $python -I -B -m cubase_mcp --help
$python
```

Keep the absolute path printed on the last line. Normal pip installation already creates a bytecode cache. No manual compilation is needed for the Python client. The help screen confirms the client entry point. The native bridge is installed separately.

## 2. Build and install the 16 bridge

Open a Visual Studio Developer PowerShell targeting **x64**, with MSVC and the Windows SDK. As an ordinary user, start in `cubase16/`. Build into a new directory. If you choose another name, use it for every `-BuildDir` below.

```powershell
$python = (Resolve-Path -LiteralPath .\.venv16\Scripts\python.exe).Path
Set-Location -LiteralPath .\native
& $python -m pip install -r .\requirements-build.txt
& $python -B .\build.py --check-sources
& $python -B .\build.py --out build-16
.\install.ps1 -Action Check -BuildDir .\build-16
```

`--check-sources` checks the source without producing a DLL. Review the build and `Check` output. The installer does not check your Cubase executable. Confirm the full host version independently.

Save work and close all Cubase and Nuendo instances. For a first installation, open a 64-bit administrator PowerShell, return to the **same `cubase16/native/` directory**, and run only the installation step there.

```powershell
.\install.ps1 -Action Install -BuildDir .\build-16
```

For a bridge already managed by this installer, use `-Action Update` instead of `-Action Install`. Keep `InstalledBuild` and any `BackupId` returned. If a receipt is missing or the installed files differ, leave them intact and follow [installation and recovery](native/INSTALL.md). Keep the 15 bridge, service and mailbox unchanged.

## 3. Connect the service

Choose [Codex TOML](examples/codex.toml) or [MCP JSON](examples/mcpServers.json). Merge the `cubase16` entry into your existing configuration. Replace `<ABSOLUTE_PATH_TO_16_PYTHON_EXE>` with the path from step 1. In JSON, use forward slashes or escape backslashes. Both examples launch the standard server with `-I -B -m cubase_mcp --profile full`.

The default host is 16.0.5.174. If you need a custom executable, pass `--cubase-exe` followed by its absolute path in this service's arguments. Avoid a global `CUBASE_EXE_PATH`, which can redirect the other client.

Start Cubase 16 at the empty Hub. Run the MCP client under the same Windows account. Reconnect and call `cubase_status`. Check `connected`, `host.version`, `cubase_pid` and `build_id`. Match the PID to the intended instance and the build ID to `InstalledBuild`. Resolve mismatches before editing. The version next to `Cubase 16 MCP` at initialization identifies the Python client.

## 4. Make a read-only first call

Open a disposable project of your own. To try the Atlas example, use a project with two Sampler Tracks carrying that name. Pass [read-first.json](examples/read-first.json) as the **arguments** to `cubase_batch`. It requests the arrangement and instrument inventory without playing or saving.

Each tool's output is in `steps[].result`. Find the step by `id` and confirm `status="ok"` before using its result. The example returns two collections.

| Step ID | Collection in that step | Use |
|---|---|---|
| `song` | `result.tracks[]` | The track's `id` identifies the target of `part_create`. |
| `slots` | `result.instruments.slots[]` | The instrument slot's `plugin_id` identifies the parameter target. |

Match the two collections on a shared, nonempty `channel_id`. If a step failed or the match is ambiguous, read the affected inventory again before targeting an instance. Names can repeat, and row order can differ between lists.

For a Sampler Track, pass the slot's `sampler_control.inspect` object unchanged to `plugin_slot_control` when available. The `inspect_preset` result's `sampler_control.source_path` identifies the assigned file. Check sound separately. To inspect specific parameters, substitute that slot's `plugin_id` and call `plugin_parameters_read` with these arguments.

```json
{"plugin_id":"<PLUGIN_ID>","query":"id:12,21,22,110,111","include_hidden":true}
```

Check each returned title, display and unit, plus `unavailable_parameters` for omissions. An amount with no unit has no confirmed semitone scale. Envelope percentages alone do not establish milliseconds.

Open the MCP resource `cubase://guide/quickstart` for positions, batching and receipts. One batch can span several native undo steps. If a write has an uncertain outcome, check the [original receipt](README.md#read-saved-receipts-offline) and current project before deciding whether to edit again.

## What was tested

The standard profile offers 84 tools. The [operation checklist](COVERAGE.md) records 348 verified actions on a 356-action baseline, with 26 additional capabilities and workflows listed separately. Tests used Cubase Pro 16.0.5.174 on Windows x64.

### Production examples

- **Swap hits.** `audio_event_edit(action="replace_clip", event=[id1, id2], source_path=wav)` targets just those events. Use `scope="track"` or `scope="project"` to include other uses of the same Pool clip.
- **Write notes and expression.** Pass `track`, `notes` and `controls` in one `midi_add_notes` call. Reuse `part_used.part_id`. Read a short page with `columns=["id","pitch","project_tick","velocity"]`.
- **Shape movement.** Inspect slots and connections with `mixer_read(channel=name, fields=["modulators"])`. Use `inspect_curve` and `set_curve` in `plugin_slot_control` for the full Shaper curve. Copy settings with `plugin_load(kind="modulator", plugin=source_plugin_id, channel=destination)`. Source links stay in place.
- **Measure an export.** Use `measure_loudness=true` on `mixdown_start` or on `wav_export_verify(action="inspect", path=wav)`. Offline synth auditions use notes at constant tempo and omit CC, pitch bend, pressure and host effects. Use an actual mixdown or the listening extension for the processed track.

### Select the tempo mode

Ask your assistant to set a fixed tempo of 136.5 BPM. These two steps can also run in a single `cubase_batch`. To follow the tempo track again, use `tempo_edit(action="set_mode", mode="track")`. For a track with multiple tempo events, use `edit_node` at a specific position.

```json
{
  "stop_on_error": true,
  "steps": [
    {"tool": "tempo_edit", "args": {"action": "set_mode", "mode": "fixed"}},
    {"tool": "tempo_edit", "args": {"action": "set_fixed_tempo", "bpm": 136.5}}
  ]
}
```

### Common operations

- Use `project_overview(identity_only=true)` for the project ID. Reference that step as `${ctx.project_id}` if its ID is ctx. A file path alone says nothing about pending edits. Check `project.document.modified` on the full overview. Null means unknown.
- Operations requiring a clip selection, including shared copies and glue, can switch the Range Tool to Object Selection and leave it active, and clear non-clip marker selections without requiring a manual empty click. Reference a single glue result as `${joined.merged_part_id}` for step joined. For groups use `merged_part_ids`.
- `track_preset` natively saves `.trackpreset` files and loads local `.trackpreset` files without MediaBay UI (consistent across direct calls, `--background-only` and `cubase_batch`), restoring internal group outputs cleanly even for duplicate-named instances and non-ASCII Cubase locales.
- `expression_map` natively imports `.expressionmap` files into the active project pool and assigns, replaces or unassigns them on MIDI/instrument tracks; Note Expression editing works alongside existing articulations and continuous directions (`Arco`, etc.).
- `markers_edit(marker_type="arranger_chain", action="edit")` supports in-place repeat-count edits by `entry_id` with single-step native Undo.
- To pick a destination, call `project_save` with `mode="headless_save_copy"` and a fresh `target_path`. A bare name uses the configured project output root. Auto Save snapshots need `--project-backup-source` pointing at an existing project.
- Peak levels and integrated loudness answer different questions. If the master meter is uninitialized, it reports `meter_initialized: false` and `silent: null` (never false silence); call `mixer_meters_read(scope="range_loudness", play_from="1:1", play_seconds=8)` for offline BS.1770 loudness measurement.

## Optional components

### Start a new project

Use your own saved empty 16 project as `template_path` in `project_create` and choose a new destination name. See [project templates](README.md#create-the-first-project). No user projects are included.

### Offline synth workers

For Init capture, preset reload checks and offline audition, follow the [16 worker build and checks](README.md#optional-offline-synth-workers). Use this release's `synth-host/` source, a complete VST 3 SDK and trusted local plug-ins. After building and testing `SynthHost`, run the installer once from `cubase16/`.

```powershell
$python = (Resolve-Path -LiteralPath .\.venv16\Scripts\python.exe).Path
& $python -I -B .\synth-host\install.py .\build-synth\host\Release\host.json --install
```

Set `CUBASE_MCP_SYNTH_HOST` in the 16 service's environment to the printed absolute `host.json` path, then reconnect. Omit `--install` to verify the local build without copying. Offline audition uses a separate instance without the Cubase channel chain.

### Live listening in the official Codex app

Standard stdio keeps listening off. For explicit opt-in, follow the [shared VST3 build instructions](../extensions/codex-listen/README.md) **only for building, validating and installing the listening plug-in**. That page's MCP launch example targets 15.

Keep `client/codex_listen.py` and `client/gpt/` from this checkout and the virtual environment at `cubase16/.venv16`. From `cubase16`, print the absolute base interpreter and entry paths. Substitute the two paths below, keeping unrelated arguments and environment variables. The Windows virtual environment launcher adds a process between Codex and the interpreter. The dedicated entry uses the base interpreter directly and imports the dependencies installed in this release's virtual environment.

```powershell
$base = & .\.venv16\Scripts\python.exe -I -c "import sys; print(sys._base_executable)"
$base
(Resolve-Path -LiteralPath .\client\codex_listen.py).Path
```

```toml
[mcp_servers.cubase16]
command = '<ABSOLUTE_PATH_TO_16_BASE_PYTHON_EXE>'
args = ['-I', '-B', '-S', '<ABSOLUTE_PATH_TO_CUBASE16_CLIENT_CODEX_LISTEN_PY>', '--profile', 'full']

[mcp_servers.cubase16.env]
CUBASE_CODEX_LISTEN = 'opt-in-v1'
```

Reconnect `cubase16`. Look for `audio_listen` in addition to the standard tools. For a file, no insert is needed. Request `delivery="audio"` with `media_preview(action="start", media_id=sound_id_or_absolute_wav)`, `wav_export_verify(action="inspect", path=wav)` or an audition in `synth_patch` to send audio to an audio-capable model. The optional `start_seconds`, `duration_seconds` and `gain_db` only affect the audition. Try a 2–3 second window first. Local playback by default does not send audio to a model. Only choose material you want the connected model to receive.

For live listening, insert Cubase Listen on the intended bus. Check the source with `audio_listen(action="status")`, enable it with `on`, take a window with `get` and disable it with `off`. Request `delivery="audio"` explicitly for audio blocks inside a batch. The dedicated entry requires the official Windows Codex app as its direct parent and the full profile. To return to standard mode, restore the ordinary interpreter and arguments and remove the opt-in variable.
