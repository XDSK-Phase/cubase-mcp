# 让助手接入 Cubase 16

[English](QUICKSTART.md) · [16 版客户端说明](README.md) · [安装与回退](native/INSTALL.zh-CN.md) · [仓库首页](../README.zh-CN.md)

**客户端 1.1.0 适配 Windows x64 上的 Cubase Pro 16.0.5.174。** 请自行准备该版本的授权宿主。发行源码包含 Python 客户端和原生桥源码，桥需要在本机构建。另见[使用说明](../NOTICE.md)和[贡献者记录](../CONTRIBUTORS.md)。

第一次可以直接请助手“找出两条都叫 Atlas 的采样器轨。各自用哪份采样，起止位置和音高包络是什么？先别改，也别播放。”助手可以在一个批次里读出轨道和乐器槽，再用通道 ID 区分同名实例。

本版原生桥 ID 为 `8616039c55412bf4`。请从同一个 [1.1.0 版本](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v1.1.0) 安装客户端并构建桥。

## 1. 安装 Python 客户端

仓库根目录的客户端供 Cubase 15 使用，16 版在 `cubase16/` 下。两版都导入 `cubase_mcp`，请分别使用独立的虚拟环境和 MCP 服务名。升级时可以新建环境，保留上一版以便回退。

在 `cubase16/` 下打开 PowerShell。软件包声明支持 Python 3.12 及以上版本，参考安装使用 **64 位 Python 3.14**。各条命令依次运行，失败时先处理报错。

```powershell
py -3.14 -m venv .venv16
$python = (Resolve-Path -LiteralPath .\.venv16\Scripts\python.exe).Path
& $python -m pip install -c .\constraints-tested.txt .
& $python -m pip check
& $python -I -B -m cubase_mcp --help
$python
```

记下最后一行打印的绝对路径。pip 默认安装会生成字节码缓存，Python 客户端无需另行编译。帮助页面能确认客户端入口可用。原生桥需要单独安装。

## 2. 构建并安装 16 版原生桥

准备 MSVC 和 Windows SDK，打开目标架构为 **x64** 的 Visual Studio 开发者 PowerShell。以普通用户从 `cubase16/` 开始。构建输出目录必须是新目录。如果更改名称，下文所有 `-BuildDir` 都要对应更改。

```powershell
$python = (Resolve-Path -LiteralPath .\.venv16\Scripts\python.exe).Path
Set-Location -LiteralPath .\native
& $python -m pip install -r .\requirements-build.txt
& $python -B .\build.py --check-sources
& $python -B .\build.py --out build-16
.\install.ps1 -Action Check -BuildDir .\build-16
```

`--check-sources` 只检查源码，不生成 DLL。核对构建结果及 `Check` 输出。安装器不检测 Cubase 可执行文件，请另行确认宿主完整版本。

保存工作，关闭所有 Cubase 和 Nuendo 实例。首次安装时打开 64 位管理员 PowerShell，回到**同一份源码的 `cubase16/native/` 目录**，只在这里执行安装步骤。

```powershell
.\install.ps1 -Action Install -BuildDir .\build-16
```

旧桥已由这套安装器管理时，将 `-Action Install` 改为 `-Action Update`。记录 `InstalledBuild` 和返回的 `BackupId`（如有）。若安装收据缺失或文件不一致，保留原件并按[安装与回退](native/INSTALL.zh-CN.md)处理。15 的桥、服务和通信目录保持原样。

## 3. 接入 MCP 服务

从 [Codex TOML](examples/codex.toml) 和 [MCP JSON](examples/mcpServers.json) 中选一份，只把 `cubase16` 条目合入现有配置。将 `<ABSOLUTE_PATH_TO_16_PYTHON_EXE>` 换成第一步得到的路径。JSON 内可用正斜杠，或对反斜杠转义。两份示例都以 `-I -B -m cubase_mcp --profile full` 启动标准服务。

默认目标为 16.0.5.174。需要自定义启动路径时，只在对应服务的参数里加 `--cubase-exe` 和可执行文件绝对路径。避免设置全局 `CUBASE_EXE_PATH`，以免另一版客户端也启动这个宿主。

打开 Cubase 16，停在未打开工程的 Hub。用同一 Windows 账户运行 MCP 客户端。重连服务并调用 `cubase_status`，查看 `connected`、`host.version`、`cubase_pid` 和 `build_id`。核对进程是否为目标实例，构建号是否等于安装时的 `InstalledBuild`。有出入时先排查再编辑。初始化回执中 `Cubase 16 MCP` 旁的版本号表示 Python 客户端版本。

## 4. 首次只读检查

打开自己的临时工程。如要试开头的例子，可以用两条都叫 Atlas 的采样器轨。将 [read-first.json](examples/read-first.json) 的内容作为 `cubase_batch` 的**参数**。它读取编排和乐器槽，不播放、不保存。

各工具的结果在 `steps[].result`。按 `id` 找到对应步骤，确认 `status="ok"` 后再使用。这份示例有两组结果。

| 步骤 ID | 该步骤内的数据路径 | 用法 |
|---|---|---|
| `song` | `result.tracks[]` | 用轨道的 `id` 指定 `part_create` 的目标轨 |
| `slots` | `result.instruments.slots[]` | 用乐器槽的 `plugin_id` 指定要读取或修改参数的实例 |

按两边相同且非空的 `channel_id` 配对。名称可能重复，列表顺序也可能不同。若有步骤失败或无法唯一对应，先重新读取相关清单。

采样器槽里如有 `sampler_control.inspect`，将整个对象原样作为 `plugin_slot_control` 的参数。`inspect_preset` 结果中的 `sampler_control.source_path` 表示已指派的文件，实际出声需另行检查。查指定参数时，把下面的占位符换成该槽的 `plugin_id`，调用 `plugin_parameters_read`。

```json
{"plugin_id":"<PLUGIN_ID>","query":"id:12,21,22,110,111","include_hidden":true}
```

一起核对参数标题、显示值和单位，缺项看 `unavailable_parameters`。未标单位的数值不能直接当作半音，包络百分比也无法直接换算成毫秒。

更多位置、批量和回执示例见 MCP 资源 `cubase://guide/quickstart`。一个批次可能产生多步原生撤销。写入结果不确定时，先核对[原请求回执](README.md#read-saved-receipts-offline)和工程现状，再决定是否继续编辑。

## 实测范围

标准配置提供 84 个工具。[分项实测表](COVERAGE.md) 按操作统计，原表 356 项里累计通过 348 项。另列 26 项新增能力和新用法。测试环境为 Windows x64 上的 Cubase Pro 16.0.5.174。

### 几个制作例子

- **换鼓点**　`audio_event_edit(action="replace_clip", event=[id1, id2], source_path=wav)` 只换这两声。`scope="track"` 或 `scope="project"` 会扩展到共用这份素材的事件。
- **弹一遍并写表情**　同一次 `midi_add_notes` 传入 `track`、`notes` 和 `controls`。乐句编号可从 `part_used.part_id` 继续引用。查音符可给 `columns=["id","pitch","project_tick","velocity"]`。
- **看调制器**　`mixer_read(channel=轨名, fields=["modulators"])` 读槽位和接线。`plugin_slot_control` 的 `inspect_curve` 和 `set_curve` 可读写 Shaper 全曲线。设置副本请用 `plugin_load(kind="modulator", plugin=源实例编号, channel=目标轨名)`，不会把原轨的接线搬走。
- **回听和测量**　给 `audio_export_render` 的 `mixdown_start` 或 `wav_export_verify` 的 `inspect` 加 `measure_loudness=true`。合成器离线试听按固定速度播放音符，不包含轨上 CC、弯音、压力或效果链。需要整条效果链时使用轨上混缩或专用监听。

### 切换速度模式

对助手说“使用固定速度，把全曲改到每分钟 136.5 拍”。下面两步可放进同一个 `cubase_batch`。需要变速时，用 `tempo_edit(action="set_mode", mode="track")` 切回速度轨。轨上有多个速度点时，指定位置并用 `edit_node` 调整。

```json
{
  "stop_on_error": true,
  "steps": [
    {"tool": "tempo_edit", "args": {"action": "set_mode", "mode": "fixed"}},
    {"tool": "tempo_edit", "args": {"action": "set_fixed_tempo", "bpm": 136.5}}
  ]
}
```

### 常用操作

- 只查工程身份时可用 `project_overview(identity_only=true)`。在一个批次里，后续步骤可以用 `${ctx.project_id}` 引用名为 ctx 的这一步。已有文件路径不代表没有新修改，普通概览中的 `project.document.modified` 才表示修改状态，未知时为 null。
- 选择片段、做共享复制或粘合时，如果当前处在范围工具或选中了标记，服务可自动切回对象选择并清理非片段选区，无需先手动点空白处。粘合一个组之后，用 `${joined.merged_part_id}` 接着改新乐句，多个组看 `merged_part_ids`。
- `track_preset` 现支持原生保存 `.trackpreset` 文件与无窗口按文件直载（直接调用、`--background-only` 与 `cubase_batch` 行为一致），支持自动恢复同名多副本的独立内部编组路由，并兼容中文界面 Cubase 保存的预设文件。
- `expression_map` 现支持将 `.expressionmap` 原生导入工程池并对单轨/多轨/`@selected` 进行指派、更换与解除；含已有奏法与持续方向（如 `Arco`）的片段现可直接写入多参数 Note Expression。
- `markers_edit(marker_type="arranger_chain", action="edit")` 现支持按 `entry_id` 原位修改既有播放链条目的重复次数，并支持一步原生撤销。
- 保存新副本时优先指定 `mode="headless_save_copy"` 和全新的 `target_path`。只给名称时使用已配置的工程输出目录。保留自动备份需先用 `--project-backup-source` 指定已有工程。
- 实时电平与整段响度是两种读数。总响度表未初始化时会如实返回 `meter_initialized: false` 与 `silent: null`（不会误作静音）；整段测量请显式调用 `mixer_meters_read(scope="range_loudness", play_from="1:1", play_seconds=8)`。

## 可选功能

### 新建工程

用自己保存的 16 版空白工程作为 `project_create` 的 `template_path`，为副本指定新名称。参见[工程模板](README.md#create-the-first-project)。发行包不附用户工程。

### 离线合成器助手

需要获取 Init 初始音色、检查预设重载或离线试听时，按 [16 版合成器构建与检查](README.md#optional-offline-synth-workers) 准备本版的 `synth-host/` 源码、完整 VST 3 SDK 和可信的本机插件。构建并测试 `SynthHost` 后，从 `cubase16/` 运行一次安装脚本。

```powershell
$python = (Resolve-Path -LiteralPath .\.venv16\Scripts\python.exe).Path
& $python -I -B .\synth-host\install.py .\build-synth\host\Release\host.json --install
```

只在 16 服务的环境中设置 `CUBASE_MCP_SYNTH_HOST`，值为脚本打印的 `host.json` 绝对路径，然后重连。不带 `--install` 时只核验构建结果，不复制文件。离线试听使用独立插件实例，不经过 Cubase 通道效果链。

### 官方 Codex 应用的实时监听

标准服务默认关闭监听。如需明确启用，参考[共享 VST3 构建说明](../extensions/codex-listen/README.md)，**只采用监听插件的构建、验证和安装步骤**。该页面的 MCP 启动示例供 15 使用。

保留同一版源码下的 `client/codex_listen.py` 和 `client/gpt/`，虚拟环境目录使用上面的 `cubase16/.venv16`。在 `cubase16` 里运行下列命令。第一条输出是基础解释器，第二条是专用入口。把两条绝对路径填入下面的配置，保留原来的其他参数与环境变量。Windows 虚拟环境的启动器会多创建一层进程，使专用入口回到普通模式。下列配置直接启动基础解释器，只加载这个 16 环境的依赖。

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

先重新连接 `cubase16`，确认标准工具之外还有 `audio_listen`。只想听已有文件时不需要插入插件。给 `media_preview(action="start", media_id=素材编号或本地WAV路径)`、`wav_export_verify(action="inspect", path=wav)` 或 `synth_patch` 的试听请求加 `delivery="audio"`，就能把音频发给支持音频内容的模型。`start_seconds`、`duration_seconds` 和 `gain_db` 只改变试听副本。建议先取 2–3 秒。默认本地播放不会把声音发给模型。只选择你愿意提供给所用模型的声音。

轨上监听需要在目标总线插入 Cubase Listen。用 `audio_listen(action="status")` 核对来源，按需 `on`、`get`，结束后 `off`。在批次里显式给 `delivery="audio"` 才直接返回音频。仅支持官方 Windows Codex 应用直接启动的 full 专用入口。恢复普通模式时还原安装步骤里的普通解释器和参数，并移除启用变量。
