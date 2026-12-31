# Cubase 16 MCP on Windows x64

This client targets Cubase Pro **16.0.5.174**. Use a separate environment for each major version. Both clients import as `cubase_mcp`. Read the repository [notice](../NOTICE.md) and [credits](../CONTRIBUTORS.md). Supply your own licensed installation. This source tree contains no DAW, prebuilt bridge, SDK, plug-in, commercial preset or project template.

[中文快速接入](QUICKSTART.zh-CN.md) · [First run](QUICKSTART.md) · [Tested scope and limitations](COVERAGE.md) · [Changelog (EN)](CHANGELOG.md) · [更新日志 (ZH)](CHANGELOG.zh-CN.md)

## Install the client

Work from `cubase16` in the repository. Only the optional listening plug-in needs the sibling `extensions` directory. In PowerShell, create a fresh 64-bit Python environment. These reference constraints target Python 3.14.

```powershell
py -3.14 -m venv .venv16
$python = (Resolve-Path -LiteralPath .\.venv16\Scripts\python.exe).Path
& $python -m pip install -c constraints-tested.txt .
& $python -I -B -m cubase_mcp --help
```

Use the absolute path to this environment's `python.exe` as the standard MCP command with arguments `["-I","-B","-m","cubase_mcp","--profile","full"]`. The installed command `cubase-mcp16` enters the same server. Other options include `--profile core`, `--profile maintenance`, `--background-only`, `--timeout`, `--project-id`, repeatable `--media-root` and `--sound-root`. See `--help` for the full list.

Use separate MCP service names and per-server settings for versions 15 and 16. If you need a custom Cubase executable, pass the path to the appropriate service only. A machine-wide `CUBASE_EXE_PATH` can direct the 15 client to a different host.

The normal wheel contains the Python package, its adapters, core data, the modulator table and display worker. The dedicated listening extension runs from the matching source checkout. Keep that checkout when using it.

The MCP initialization reply identifies this server as `Cubase 16 MCP`. Its version is the Python client version.
The installed package reads its release metadata. The source launcher reads the matching checkout's `pyproject.toml`.
Check the installed version with `& $python -I -B -c "import cubase_mcp as c; print(c.__version__)"`.
If a loose copy reports `0+unpackaged`, restore its complete checkout or install the reviewed release.
Use `cubase_status` separately for the running host and bridge build.

### Optional first-use cache

A normal pip installation already builds bytecode. If you installed without bytecode, run the following once to create a source-checked cache for this package in the 16 environment. This can reduce startup time when reconnecting. No cache needs to be shipped.

```powershell
& $python -I -B -m compileall -q -f -j 1 --invalidation-mode checked-hash .\.venv16\Lib\site-packages\cubase_mcp
```

## Connect the 16 bridge

The Python installation does not install or launch the native bridge. Build it from the same release and follow [installation and recovery](native/INSTALL.md) or [中文说明](native/INSTALL.zh-CN.md). For an update, use a new build directory and use the same `-BuildDir` for both Check and Update. Keep the previous environment, bridge backup ID and prior source checkout for rollback.

Run the host and client as the same Windows user with the same local application data folder. The 16 default mailbox is `%LOCALAPPDATA%\Cubase MCP\cubase-internals\hosts\c16_0_5_174`. Server startup creates that directory. For a custom bridge root, supply the exact absolute directory ending in `hosts\c16_0_5_174` to `--mailbox` or a direct Python `NativeMailbox` constructor. Both check the resolved endpoint. The Python constructor alone does not create a mailbox. The default build is 16.0.5.174. `--host 16` and `--host 16.0.5.174` select the same build.

Recovery records default to `%LOCALAPPDATA%\Cubase MCP\requests16\c16_0_5_174\requests.sqlite3`. A custom `--state-dir` or an explicit Python journal selects its own storage. Keep a stable journal per host across upgrades. Verify the loaded build, version and project with `cubase_status` before editing. Resolve uncertain writes using the original request record and avoid automatic retries. Leave the 15 installation, mailbox and recovery journal intact.

### Read saved receipts offline

Run the diagnostic from the same Python environment. Substitute an actual request ID from a prior reply and keep all digits intact.

```powershell
& $python -I -B -m cubase_mcp.diagnose_receipt 123456789
```

The default is the 16 recovery journal above. If your server uses a custom `--state-dir`, pass that same directory here. A supplied directory is used as given. The diagnostic opens the journal read-only. It can also summarize saved files using `--survey` or read the last N traced operations with `--recent N --trace-dir <directory>`. Those two modes do not need a journal. Missing rows are inconclusive. Check the original request before deciding whether another edit is appropriate.

If only another version of Cubase is running, use its own client, interpreter and bridge. This package does not switch to 15 with `--host`. For a disconnected 16 session, check the 16 mailbox and `CodexMultiBridge16.dll`, then call `cubase_status`.

## Create the first project

For a clean starting point, save an empty Cubase 16 project as a normal `.cpr` in a folder you control. Use a new destination name for the copy. In this `project_create` example, substitute the absolute path to your own file.

```json
{"name":"Example","template_path":"<absolute path to MyEmpty16.cpr>"}
```

To list available templates, pass `{"list_templates":true}`. Choose an existing template by name or use its explicit path. Cubase can ask for a project folder when opening a template. The 16 creation route needs an existing source file and does not create an empty session through the Hub when the file is missing.

For blank projects, an explicit `template_path` takes precedence. Otherwise set `CUBASE_MCP_EMPTY_TEMPLATE` to the full path of your saved project, or keep a dedicated blank file under `%LOCALAPPDATA%\Cubase MCP\templates`. Automatic lookup tries `empty.cpr`, `blank.cpr`, `empty16.cpr`, `empty_cubase16.cpr` and finally `empty_cubase15.cpr`, in that order. A generic file may take precedence over a 16-specific name. The last name is a compatibility source for a copy and does not connect to Cubase 15. To guarantee a particular source, pass `template_path`.

## Sound libraries

The 16 catalog defaults to `%LOCALAPPDATA%\Cubase MCP\library16\c16_0_5_174\sound-index.sqlite`. Existing catalogs and snapshots are left in place. Set the 16 service's `CUBASE_MCP_SOUND_INDEX` to another full local filename for custom storage. Sharing that file between clients also shares search results and catalog rebuilds. Use separate files when library roots differ. `media_search(refresh=true)` without a folder rebuilds the chosen index for the current roots. It does not remove the underlying samples or presets. Snapshot storage is unchanged and can be selected with `CUBASE_MCP_SNAPSHOT_DIR`.

## Optional offline synth workers

This source release includes the worker project in `synth-host/source`. The Python wheel and the Cubase bridge do not contain worker executables. Ordinary file edits work without them. To capture an Init state, verify an instrument reload, audition or open an isolated editor, install the optional workers. Use only trusted local plug-ins and your own trusted build. Workers run as your Windows user and can access local resources.

Use Windows x64, 64-bit Python 3.12+, CMake 3.25+, Visual Studio with Desktop development with C++ and the Windows SDK, and your own complete Steinberg VST 3 SDK checkout including its license, base, cmake, pluginterfaces and public.sdk. The SDK and plug-ins are not included. Run from `cubase16` in an x64 Developer PowerShell with a fresh build folder. Adjust the generator and SDK path for your machine. Continue only if each step succeeds.

```powershell
$env:VST3_SDK = (Resolve-Path -LiteralPath (Join-Path $HOME 'SDKs/vst3sdk')).Path
cmake -S synth-host -B build-synth -G "Visual Studio 18 2026" -A x64 "-DSDK=$env:VST3_SDK"
if ($LASTEXITCODE) { throw 'Configuration failed' }
cmake --build build-synth --config Release --target SynthHost
if ($LASTEXITCODE) { throw 'Worker build failed' }
ctest --test-dir build-synth -C Release --output-on-failure --no-tests=error
if ($LASTEXITCODE) { throw 'Worker checks failed' }
$hostFile = & $python -I -B synth-host/install.py build-synth/host/Release/host.json --install
if ($LASTEXITCODE) { throw 'Worker installation failed' }
$env:CUBASE_MCP_SYNTH_HOST = $hostFile
```

Set `CUBASE_MCP_SYNTH_HOST` in the **16 server's environment** to the absolute path printed by the installer and reconnect that client. The PowerShell example sets it for the current shell only. You can also verify a release without copying it by omitting `--install`. The same schema-1 manifest is used in either location. Keep it with PatchDesk.exe, Wire.exe, NexusGraph.exe and VST3-SDK-LICENSE.txt. Each requested worker is verified against its declared SHA-256 before use. These checks detect inconsistencies. A manifest cannot authenticate an untrusted build. Never pass a worker path in a preset or tool arguments.

The installer creates a versioned per-user directory under `Cubase MCP/PatchDesk16/workers` in Local AppData. It leaves previous releases and the 15 client alone. Revert by pointing the 16 server to its previous manifest or remove the variable to disable workers. Do not add workers to the VST3 scan path. The three CTest checks cover manifest consistency and startup argument guards. Verify a fresh instrument instance and a known audible layer separately.

`synth_patch` retains phrase selection and `preroll_seconds`. Phase Plant preview preparation includes the actual worker digest and available timing. Missing timing or a reached budget gives no guarantee about layer readiness. Audition the layer of interest on its own. Offline previews use a separate plug-in instance without the Cubase channel chain.

## Optional listening in the official Codex app

The source entry is `client\codex_listen.py` and loads the `client\gpt` modules from the same tree. The ordinary wheel does not include these files.

Standard stdio keeps listening off. For the dedicated entry, retain the **same source release** as the Python environment. After explicit consent, configure the official Codex app to start that environment's `python.exe` directly with `["-I","-B","<absolute path to cubase16\\client\\codex_listen.py>","--profile","full"]` using the actual absolute script path. Set `CUBASE_CODEX_LISTEN=opt-in-v1` only for this entry. The official parent identity and full profile checks still apply. Other clients use ordinary stdio. Use [the plug-in build instructions](../extensions/codex-listen/README.md) for the audio plug-in only. Its client example targets the root 15 package. For 16 use the command above and omit any 15 mailbox. Building the plug-in does not enable capture. Enable listening explicitly only when needed and turn it off afterwards.
