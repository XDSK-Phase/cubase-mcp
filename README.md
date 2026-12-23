# Cubase MCP for Windows

**English** · [简体中文](README.zh-CN.md) · [Try it offline](#try-it-offline) · [Connect Cubase](#connect-cubase) · [Tool reference](docs/TOOLS.md) · [Feedback](#feedback)

Edit MIDI, shape synth patches, automate a mix and export stems in **Cubase Pro 15** with Claude, Codex, Cursor or another local MCP client. Select a part, describe the change and press play in the same project.

> “Copy the selected piano part to bar 9, pedal and all. On the copy, lower the velocity of every note below C3 by 8. Leave the timing alone.”

![MIDI test showing keys, bass and sustain. CC64 is released 113 ticks after the first notes end, before the tempo drops from 120 to 104 BPM.](docs/midi-roundtrip.svg)

**The pedal comes up 113 ticks after the keys.** Run the [offline MIDI example](scripts/midi_roundtrip.py) to split this file into tracks and merge them again. The test checks every event, including the pedal release at tick 593 and the tempo change on beat 3.

**Live editing** requires Windows 10 or 11 (x64) and a verified match for `Cubase15.exe` **15.0.30.287**. You build the bridge from source. You can **try MIDI and preset editing offline** without a DAW or bridge. [Check compatibility](#connect-cubase) · [Source and usage terms](NOTICE.md)

## What would you change in your session?

| In Cubase | Ask your assistant |
| --- | --- |
| A bend lands too early | “Move the last pitch bend point in this part 12 ticks later. Keep the notes and the rest of the bend where they are.” |
| One note needs expression | “What Note Expression types does this instrument support? If it offers tuning, bend only the top note of the last chord.” |
| The delay should catch one word | “On the vocal, raise Send 2 from −26 to −8 dB over the last beat of bar 8. Bring it back down on bar 9.” |
| Two gate plug-ins share a name | “Route the Trigger MIDI track to the gate in insert 3 on Pad. Leave the one on Bass alone.” |
| A synth tail is too long | “Set ENV 1 Release in this Vital preset to 85 ms and save a new copy. Keep the original.” |
| You need stems | “Export bars 1–8 of Kick and Snare as separate 24-bit WAVs. Keep my mute and solo settings.” |

[Explore synth editing and audio A/B](#sound-design-and-listening) · [Browse all 81 default tools](docs/TOOLS.md)

The [stem exporter](docs/INTERACTION.md) renders each chosen Cubase channel separately. Existing mutes, solos and routing still affect the audio. For a new audio track inside the project, ask for **Render in Place**.

## Try it offline

Use PowerShell with Git and 64-bit Python 3.12 or later on Windows. The commands below use Python 3.14 and the [tested dependency versions](constraints-tested.txt).

```powershell
git clone https://github.com/XDSK-Phase/cubase-mcp.git
cd cubase-mcp
py -3.14 -m venv .venv
$python = ".\.venv\Scripts\python.exe"
& $python -m pip install -c constraints-tested.txt .
& $python scripts/midi_roundtrip.py
```

Look for `PASS | Type 1 | 480 PPQ | 3 tracks | tempo, notes, channels and pedal events preserved`. The script starts a local MCP server and uses temporary files. It never opens Cubase.

For Python 3.12 or 3.13, select that version in the `py` command and install with `& $python -m pip install .` instead of the constrained install.

<details>
<summary>Try a Vital preset, list the 81 default tools or run the tests</summary>

```powershell
& $python scripts/synth_roundtrip.py
& $python scripts/catalog.py --profile full
& $python -B -m unittest discover -s tests -v
```

The [Vital test](scripts/synth_roundtrip.py) sets ENV 1 Release to 85 ms in a temporary preset and reads it back without loading Vital. The [catalog](scripts/catalog.py) asks the installed server for its tool list over stdio. See [test coverage](docs/VALIDATION.md) and [test instructions](docs/TESTING.md).

</details>

## Connect Cubase

> [!WARNING]
> The native bridge runs inside Cubase and uses undocumented interfaces identified through reverse engineering. It can modify projects or crash the host. Read [NOTICE.md](NOTICE.md), back up your work and start in a disposable project.

### 1. Check your build

Use the Python environment from the offline setup. In a new PowerShell window, go to the repository root and set `$python` again.

```powershell
$python = ".\.venv\Scripts\python.exe"
& $python scripts/check_host.py
```

For a custom install, use `& $python scripts/check_host.py --exe "D:\Steinberg\Cubase 15\Cubase15.exe"`. The script checks the file's SHA-256. **If it does not match, do not install the bridge.** You can still use the offline tools.

### 2. Build and install the bridge

You need a licensed copy of Cubase Pro, Visual Studio with **Desktop development with C++** (MSVC x64) and the Windows SDK. The repository ships source only. See the [build guide](native/README.md) and [installation, upgrade and removal guide](native/INSTALL.md).

From the repository root in an **x64 Native Tools Command Prompt for Visual Studio**, run the build script.

```bat
python native\build.py
```

Save your work and close Cubase and Nuendo. In a **regular PowerShell** window at the repository root, create the local mailbox and check the installation target.

```powershell
New-Item -ItemType Directory -Path "$env:LOCALAPPDATA\Cubase MCP\cubase-internals" -Force | Out-Null
.\native\install.ps1 -Action Check
```

If the target is occupied or the check fails, follow the [installation guide](native/INSTALL.md) before proceeding. For a clean installation, open **64-bit PowerShell as administrator** in the same directory. Confirm the check matches, then install.

```powershell
.\native\install.ps1 -Action Check
.\native\install.ps1 -Action Install
```

Launch Cubase and stay at the Hub. In the original **regular PowerShell** window, run `& $python scripts/connection.py --host`. Check for `connected: true`, `pending_receipts: 0` and a `build_id` matching `native/build/build.json`.

### 3. Connect your assistant

Generate the entry for your local Python environment. These commands print configuration without changing your settings.

```powershell
& $python scripts/config.py --format json
& $python scripts/config.py --format toml
```

Use the JSON entry in clients that accept `mcpServers`, such as Claude Desktop or Cursor. For Codex, merge the TOML entry into `~/.codex/config.toml`. Run one active MCP server against the session at a time.

For a **read-only first request**, open a test project and select a MIDI part.

> “Which project and part are selected? Show the first four notes and any CC64 pedal events. Don't change anything.”

<details>
<summary>Manual configuration for JSON clients, Codex and Claude Code</summary>

Replace the example paths with your own. The generated entry above includes your actual local paths.

```json
{
  "mcpServers": {
    "cubase": {
      "command": "C:\\path\\to\\cubase-mcp\\.venv\\Scripts\\python.exe",
      "args": [
        "-I",
        "-m",
        "cubase_mcp",
        "--profile",
        "full",
        "--mailbox",
        "C:\\Users\\<you>\\AppData\\Local\\Cubase MCP\\cubase-internals"
      ]
    }
  }
}
```

### OpenAI Codex (`~/.codex/config.toml`)

```toml
[mcp_servers.cubase]
command = "C:\\path\\to\\cubase-mcp\\.venv\\Scripts\\python.exe"
args = ["-I", "-m", "cubase_mcp", "--profile", "full", "--mailbox", "C:\\Users\\<you>\\AppData\\Local\\Cubase MCP\\cubase-internals"]
startup_timeout_sec = 60
tool_timeout_sec = 300
```

### Claude Code

```powershell
claude mcp add cubase -- "C:\path\to\cubase-mcp\.venv\Scripts\python.exe" -I -m cubase_mcp --profile full
```

</details>

<details>
<summary>Profiles, command-line options and environment variables</summary>

`core` exposes 49 tools, `full` exposes 81 by default and `maintenance` exposes 84 including UI diagnostics. See the [full schema](docs/tools.full.json), [8 resources and 6 workflow prompts](docs/TOOLS.md) or [Python client and batching examples](docs/STDIO-CLIENT.md).

| Option / Variable | Default | Description |
| --- | --- | --- |
| `--profile` | `full` | Tool profiles include `core` (49 tools), `full` (81 tools), or `maintenance` (84 tools) |
| `--mailbox` / `CUBASE_BRIDGE_ROOT` | `%LOCALAPPDATA%\Cubase MCP\cubase-internals` | Local bridge mailbox directory (must match the Windows account running Cubase, avoid synced or shared drives) |
| `--timeout` | `6.0` | Per-request timeout in seconds for native bridge responses |
| `--media-root` | *(none)* | Authorized local WAV sample folder (repeatable) |
| `--sound-root` / `CUBASE_MCP_SOUND_ROOTS` | Standard VST3 Presets | Additional preset/sound library roots for `media_search` and `instrument_preset_load` (repeatable) |
| `--state-dir` | Local default | Directory for the SQLite durable write recovery journal |
| `--project-id` | *(none)* | Pin host tools to a single verified project session ID from `project_overview` |
| `--project-output-root` | *(none)* | Authorized folder for `project_save` copies |
| `--cubase-exe` / `CUBASE_EXE_PATH` | Auto-discovered | Explicit path to `Cubase15.exe` for `cubase_launch` |
| `--background-only` | `false` | Disable window-opening operations (`plugin_load`, `audio_import`, legacy Save As) |
| `CUBASE_MCP_EMPTY_TEMPLATE` | `%LOCALAPPDATA%\Cubase MCP\templates\empty.cpr` | Blank `.cpr` template used by `project_create` |
| `CUBASE_MCP_SYNTH_HOST` | *(unset)* | Path to locally built `host.json` to enable offline VST3 auditioning & Init patching |

</details>

## Sound design and listening

Use [synth_patch](docs/SYNTH.md) to inspect and edit supported Serum 2, Vital, Phase Plant, Spire and NEXUS presets. [Kontakt 8](docs/UPGRADE-1.3.md) has separate rack, snapshot and routing controls.

For audio, build the optional extensions with your own [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk). Both are off by default.

- [Offline synth host](extensions/synth-host/README.md) loads installed VST3 plug-ins in isolation for Init patches, preset reload checks and loudness-matched A/B playback.
- [Cubase Listen](extensions/codex-listen/README.md) uses an opt-in VST3 tap and a separate entry point to capture a phrase from a live bus.

Want to hear a change in context? With Cubase Listen installed and enabled, try “Capture bars 9–12 of the mix as A. Wait for my edit, then capture those bars as B and match their loudness.”

## Feedback

**What did you still have to reach for the mouse to do?** [Open an issue](https://github.com/XDSK-Phase/cubase-mcp/issues/new/choose) in English or Chinese with your Cubase build, the request you tried and what happened. A small example that works in an empty project helps us reproduce it. If you find this useful, a star is welcome.

Keep personal paths, credentials, configs, logs, projects, commercial presets and audio out of public reports.

## How it works

A local Python server speaks [MCP](https://modelcontextprotocol.io) over stdio. Live requests go through a per-user mailbox to the C++ bridge inside Cubase. Read about [the architecture](docs/ARCHITECTURE.md), [large-project reads](docs/PAGING.md) and [verified workflows](docs/VALIDATION.md).

- Only connect trusted clients. Run the server and Cubase under the same Windows account. Keep the mailbox off shared or synced drives.
- Your client may send project metadata and any explicitly enabled screenshots or audio to your model provider. Use material you have permission to share.
- Get current IDs from `project_overview` and `arrangement_read`. Refresh them after switching projects. If a write times out or returns `result_unknown`, read the affected state before retrying.

**Source available for inspection and local use.** The project has no general open-source license. Cubase and VST are trademarks of Steinberg Media Technologies GmbH. This independent project has no affiliation with or endorsement from Steinberg, Yamaha or the referenced plug-in vendors. [Full notice](NOTICE.md)
