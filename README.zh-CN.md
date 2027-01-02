# Cubase MCP for Windows

[English](README.md) · **简体中文** · [工具索引](docs/TOOLS.md) · [连接 Cubase](#连接-cubase) · [离线试用](#离线试用) · [反馈](#反馈) · [贡献者](#贡献者)

## 先选你电脑上的 Cubase 版本

| Windows x64 | 对应版本 | 能做什么 | 从这里开始 |
| --- | --- | --- | --- |
| Cubase Pro 16.0.5.174 | **1.1.0** · 84 个标准工具 | 钢琴卷帘窗真实选音高亮与移调/长度/音阶助手检查器、双端扫弦、MIDI 清理/修剪/微移、歌词与奏法、表情映射导入与指派、单音表情、原生轨道预设保存/直载、编排播放链反复、堆栈、调制、通道条自动化、混音和分轨导出 | [中文接入](cubase16/QUICKSTART.zh-CN.md) · [实测覆盖表](cubase16/COVERAGE.md) · [更新日志](cubase16/CHANGELOG.zh-CN.md) |
| Cubase Pro 15.0.30.287 | 2.0.0 · 81 个标准工具 | 工程、MIDI、音频、音色、自动化、路由和导出 | [工具清单](docs/TOOLS.md) · [安装](#连接-cubase) |

16 的源码、安装和回退放在 [cubase16/](cubase16/)。15 沿用仓库根目录。两版可以共存，请分别配置 Python 环境、原生桥和服务名。安装前核对完整版本号，其他版本尚未验证。

## Cubase 16 新增了什么

[1.1.0 版本说明](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v1.1.0) · [安装与回退](cubase16/QUICKSTART.zh-CN.md) · [逐项实测](cubase16/COVERAGE.md)

先说你想改什么。比如“把副歌第二遍的五个军鼓换成这个 WAV，其他鼓点和时间都保留”。助手可以用事件编号点名这五声，换完还能撤销。你也可以直接指定音符、旋钮、控制器、轨道或文件。

| 你在 Cubase 中使用的区域 | 16 版可以直接做的事 |
| --- | --- |
| 工程、编排与和弦 | 新建与切换工程，改固定速度或速度轨，设置和弦跟随，修改编排段与播放链，跨轨复制和反复粘贴 |
| 钢琴卷帘与 MIDI | 在钢琴卷帘窗原生高亮选音（`project_select`），读写移调、长度、音阶助手与双端扫弦检查器偏好，执行音符清理/修剪/微移，给空轨一次写入音符与 CC，编辑弯音与单音表情，操作共享乐句并读写多轨 MIDI 文件 |
| 音频与采样 | 按事件、轨道或工程范围换鼓声，编辑片段、偏移、音量和淡化，处理时间拉伸与移调，载入采样器 |
| 乐器与音色 | 保存、载入整组轨道预设，组合乐器堆栈，调整 Kontakt 已发布的控件，从初始音色开始编辑并做等响 A/B |
| 混音与调制 | 插入效果、侧链与发送，操作 12 种调制器，改 Shaper 曲线、步进序列和脚本，连接目标、换序、跨轨复制设置 |
| 自动化与交付 | 按点修改自动化，读取电平和响度，导出混音或分轨，从成品 WAV 直接测响度与峰值 |

五轮制作盲测和一轮工程管理补测覆盖了 84 个标准工具。原有 356 项操作中，累计 348 项在实机验证通过。[完整清单](cubase16/COVERAGE.md) 标明了要开编辑器、需要手动完成或尚未实测的操作。官方 Codex 应用可另外启用[试听与实时监听](cubase16/QUICKSTART.zh-CN.md#官方-codex-应用的实时监听)。

## Cubase 15 使用说明

通过 Claude、Codex、Cursor 等本地 MCP 客户端操作 **Cubase Pro 15**。默认提供 **81 个工具**、[8 个资源与 6 个提示词](docs/TOOLS.md#mcp-resources-8)。可指定当前选区、轨道名，也能精确到单个音符、自动化点或插件实例。

**实机要求**为 Windows 10/11 x64、指纹匹配的 `Cubase15.exe` **15.0.30.287** 和自行编译的原生桥。[检查兼容性](#连接-cubase) · [使用声明](NOTICE.md)

**[2.0.0 升级说明](docs/UPGRADE-2.0.md#中文升级说明)** · [更新日志](CHANGELOG.zh-CN.md) · [实机结果](docs/VALIDATION.md) · [排查回执](docs/RECEIPTS.md)

助手批量编辑时，你可以随手按播放。音符和推子编辑可以继续，工具发现你已接手播放后，会放弃批次里过期的停播命令。分轨导出在文件之间停下时，可用 `remaining_args` 接着导出剩下的通道。

## Cubase 功能覆盖

| Cubase 对象 | 支持的操作 |
| --- | --- |
| [工程与历史](docs/TOOLS.md#project--session-11) | 启动或连接宿主，新建、打开、切换、保存、另存及关闭工程，查看未保存状态，分别查询和撤销、重做工程与 MixConsole 的操作。 |
| [工程窗口与选区](docs/TOOLS.md#project--session-11) | 读取轨道、Part 和事件，混选多类轨道，选中 MIDI Part、音频事件或音频 Part，缩放到指定小节，收起下方区。 |
| [走带控制](docs/TOOLS.md#transport-tempo--markers-5) | 播放、停止、按小节或秒定位、设置左右定位器、开关循环与节拍器、跳转标记。 |
| [速度/拍号/标记](docs/TOOLS.md#transport-tempo--markers-5) | 设置固定速度，编辑跳变或渐变速度节点、拍号变化、位置标记和循环标记。 |
| [轨道与文件夹](docs/TOOLS.md#tracks-folders-parts--audio-events-16) | 批量创建 MIDI、乐器、音频、编组、FX 和文件夹轨。改名、排序、着色、归入文件夹、展开、折叠、删除。为支持的轨道切换单声道或立体声，加载多轨预设。 |
| [MIDI Part](docs/TOOLS.md#tracks-folders-parts--audio-events-16) | 新建、移动、修剪、滑移、拉伸、切分、粘合和删除。可连同 CC 跨轨或多次复制。 |
| [音频事件](docs/TOOLS.md#tracks-folders-parts--audio-events-16) | 导入 WAV，移动、裁剪、切分、成组复制、删除。设置事件增益、静音、淡入淡出和交叉淡化。可单独改受支持的音频 Part 子事件的增益与静音。 |
| [键盘编辑器](docs/TOOLS.md#midi-notes-expression--controllers-18) | 读取选中音符，逐音或批量改音高、力度、释放力度、落点、时值和静音。支持三连音量化、摇摆、移调、连奏、力度渐变及写入和弦。 |
| [MIDI 控制器](docs/TOOLS.md#midi-notes-expression--controllers-18) | 读写 CC、弯音、通道触后、复音触后、Program Change 和 SysEx。绘制 CC 渐变，改音符或 CC 的 MIDI 通道。 |
| [Note Expression](docs/TOOLS.md#midi-notes-expression--controllers-18) | 为支持的 VST3 乐器读取、添加、修改和删除单个音符的表情曲线点。 |
| [MixConsole](docs/TOOLS.md#mixer-routing--automation-14) | 读写推子、声相、静音和独奏。临时调整后按需恢复。读取通道峰值、削波、主输出 LUFS、LRA 和真峰值。 |
| [输入输出与发送](docs/TOOLS.md#mixer-routing--automation-14) | 查询可选目标，设置音频输入输出、MIDI 端口和通道。调整发送 1–8 的目标、电平、声相及推子前后位置，连接侧链。 |
| [自动化](docs/TOOLS.md#mixer-routing--automation-14) | 读写音量、声相、静音、发送电平和插件参数曲线。按点 ID 批改数值、时间和形状，平移或替换一段自动化。显示或收起已用自动化。 |
| [通道条](docs/TOOLS.md#mixer-routing--automation-14) | 查看 6 个槽位，加载或移除内置模块，批量调整模块参数。 |
| [VST 乐器与插入](docs/TOOLS.md#plugins-synth-patching--kontakt-8-10) | 搜索、加载和移除插件。查看实例，移动、重排或旁通插入效果。插槽状态仍匹配时可恢复原顺序。按插件提供的显示单位或归一化值调参，读回实际值。 |
| [音色与 Kontakt 8](docs/TOOLS.md#plugins-synth-patching--kontakt-8-10) | 加载预设，为支持的合成器保存和恢复轨上快照。管理 Kontakt 8 机架、音色槽、快照、控制映射及各槽的 MIDI 和音频输出路由。 |
| [素材与 MediaBay](docs/TOOLS.md#media-export--batch-execution-7) | 查询 MediaBay 本地缓存，按名称、插件、调性或 BPM 搜索素材，预听 WAV。 |
| [文件与渲染](docs/TOOLS.md#media-export--batch-execution-7) | 在 MIDI Part 与 MIDI 文件间导入导出。混缩总线，按名称、选区或全部通道分轨导出 WAV，无需改静音或独奏。支持就地渲染和 WAV 文件校验。 |

[完整工具清单](docs/TOOLS.md) · [参数定义](docs/tools.full.json) · [导出选项](docs/INTERACTION.md) · [Kontakt 8](docs/UPGRADE-1.3.md)

**批量操作**可以通过 [`cubase_batch`](docs/STDIO-CLIENT.md) 引用上一步的结果，例如新建编组后，直接用返回的 ID 把多条轨道路由到这个编组。每一步单独报告结果，撤销沿用 Cubase 原生历史，一次批处理可能对应多次撤销。

## 文件工具与可选扩展

- **标准 MIDI 文件**可离线检查、拆分与合并。
- **表情映射**可在 Cubase 15 的 `.expressionmap` 文件中按 Sound Slot 分别设置起音提前量（Attack Compensation）和切换提前量（Separation）。编辑文件不会移动 MIDI 音符或自动给轨道指派映射。
- **[合成器预设](docs/SYNTH.md)**支持离线查看、修改和对比 Serum 2、Vital 和 Phase Plant 的部分预设格式。启用[离线合成器宿主](extensions/synth-host/README.md)后，可用本机安装的 VST3 从 Init 开始做音色、重载核对和等响 A/B 试听，涵盖 Spire 和 NEXUS。各插件支持范围见指南。
- **[Cubase Listen](extensions/codex-listen/README.md)** 可按小节或时间范围截取总线音频，把两次回放匹配响度后对比。需要单独的 MCP 入口、VST3 监听插件和支持接收音频的客户端。

两个扩展默认关闭，需使用自己的 [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) 在本机编译。另有 [`maintenance` 工具集](docs/TOOLS.md#maintenance-tools-maintenance-profile-only--3)，额外提供窗口控制、截图和 Cubase 命令三个工具。

## 离线试用

请先在 Windows 上安装 Git 和 64 位 Python 3.12 或更高版本。下方的 PowerShell 命令使用 Python 3.14 和[已验证的依赖版本](constraints-tested.txt)。

```powershell
git clone https://github.com/XDSK-Phase/cubase-mcp.git
cd cubase-mcp
py -3.14 -m venv .venv
$python = ".\.venv\Scripts\python.exe"
& $python -m pip install -c constraints-tested.txt .
& $python scripts/midi_roundtrip.py
```

最后一行应为 `PASS | Type 1 | 480 PPQ | 3 tracks | tempo, notes, channels and pedal events preserved`。脚本会在本机启动临时 MCP 服务，使用临时文件，全程无需打开 Cubase。

使用 Python 3.12 或 3.13 时，把 `py` 命令里的版本换成对应版本，安装依赖那一行改为 `& $python -m pip install .`。

<details>
<summary>查看离线示例中的音符、踏板和速度变化</summary>

![离线 MIDI 测试中的键盘、贝斯与延音踏板。第一组音符结束后 113 tick 才松开踏板，第 3 拍速度从 120 降到 104 BPM。](docs/midi-roundtrip.svg)

**手指离键后，踏板又踩了 113 tick。** 图里的[离线 MIDI 示例](scripts/midi_roundtrip.py)在第 480 tick 松键，第 593 tick 松踏板。你可以把它拆成单轨再合并，脚本会逐个比对 MIDI 事件，连松踏板的时机和第 3 拍的变速都会核对。

</details>

<details>
<summary>试改 Vital 预设、列出默认的 81 个工具，或运行单元测试</summary>

```powershell
& $python scripts/synth_roundtrip.py
& $python scripts/catalog.py --profile full
& $python -B -m unittest discover -s tests -v
```

[Vital 测试](scripts/synth_roundtrip.py)会把临时预设的 ENV 1 Release 改成 85 ms，再读回来核对，无需加载 Vital。[工具目录脚本](scripts/catalog.py)通过 stdio 向本机安装的服务查询工具清单。另见[验证范围](docs/VALIDATION.md)与[测试说明](docs/TESTING.md)。

</details>

## 连接 Cubase

> [!WARNING]
> 原生桥在 Cubase 进程内运行，使用通过逆向分析识别的未公开接口。操作可能改动工程或导致宿主崩溃。请先阅读[使用声明](NOTICE.md)，备份作品，再用临时工程试用。

### 1. 核对版本

沿用离线试用时创建的 Python 环境。如果新开了 PowerShell 窗口，请进入仓库根目录并重新设置 `$python`。

```powershell
$python = ".\.venv\Scripts\python.exe"
& $python scripts/check_host.py
```

如果安装在其他位置，可运行 `& $python scripts/check_host.py --exe "D:\Steinberg\Cubase 15\Cubase15.exe"`。脚本会核对文件的 SHA-256。**如果指纹不匹配，请勿安装原生桥。** 离线工具仍然可以使用。

### 2. 编译和安装原生桥

你需要已获授权的 Cubase Pro、装有 **使用 C++ 的桌面开发** 组件的 Visual Studio（MSVC x64）和 Windows SDK。仓库仅提供源码。详见[编译指南](native/README.md)和[安装、升级与卸载指南](native/INSTALL.md)。

打开 **x64 Native Tools Command Prompt for Visual Studio**，进入仓库根目录，运行编译脚本。

```bat
python native\build.py
```

保存工作并退出 Cubase 和 Nuendo。在仓库根目录打开**普通 PowerShell**，创建本地通信目录并检查安装目标。

```powershell
New-Item -ItemType Directory -Path "$env:LOCALAPPDATA\Cubase MCP\cubase-internals" -Force | Out-Null
.\native\install.ps1 -Action Check
```

如果目标已有文件或预检失败，请先查阅[安装指南](native/INSTALL.md)。首次安装时，在同一目录以**管理员身份打开 64 位 PowerShell**，再次检查无误后再执行安装命令。

```powershell
.\native\install.ps1 -Action Check
.\native\install.ps1 -Action Install
```

启动 Cubase，停在空 Hub。回到之前的**普通 PowerShell** 窗口，运行 `& $python scripts/connection.py --host`。确认 `connected: true`、`pending_receipts: 0`，并且 `build_id` 与 `native/build/build.json` 一致。

### 3. 接入助手

用下面两条命令生成适合本机的配置。它们只会打印配置内容，原有设置保持不变。

```powershell
& $python scripts/config.py --format json
& $python scripts/config.py --format toml
```

Claude Desktop 和 Cursor 等支持 `mcpServers` 的客户端使用 JSON。Codex 用户可把 TOML 配置合并到 `~/.codex/config.toml`。多个客户端连接同一工程时，请协调写入。请求号能跨连接查询，单靠它无法判断是谁在键盘前操作。

**第一次可以先试只读操作。** 打开一个测试工程，选中一段 MIDI，然后问助手。

> 我当前打开的是哪个工程，选中了哪一段？列出前四个音符和这段里的 CC64 踏板事件，先不要改动。

<details>
<summary>手动配置 JSON 客户端、Codex 和 Claude Code</summary>

请把示例路径换成本机路径。上面的配置生成命令会自动填好路径。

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
        "C:\\Users\\<你的用户名>\\AppData\\Local\\Cubase MCP\\cubase-internals"
      ]
    }
  }
}
```

### OpenAI Codex（`~/.codex/config.toml`）

```toml
[mcp_servers.cubase]
command = "C:\\path\\to\\cubase-mcp\\.venv\\Scripts\\python.exe"
args = ["-I", "-m", "cubase_mcp", "--profile", "full", "--mailbox", "C:\\Users\\<你的用户名>\\AppData\\Local\\Cubase MCP\\cubase-internals"]
startup_timeout_sec = 60
tool_timeout_sec = 300
```

### Claude Code

```powershell
claude mcp add cubase -- "C:\path\to\cubase-mcp\.venv\Scripts\python.exe" -I -m cubase_mcp --profile full
```

</details>

<details>
<summary>工具集、命令行参数和环境变量</summary>

`core` 提供 49 个工具，默认的 `full` 提供 81 个，`maintenance` 包含界面诊断等共 84 个。可查阅[完整参数定义](docs/tools.full.json)、[8 个资源与 6 个工作流提示词](docs/TOOLS.md)和 [Python 客户端与批量操作示例](docs/STDIO-CLIENT.md)。

| 参数 / 环境变量 | 默认值 | 说明 |
| --- | --- | --- |
| `--profile` | `full` | 可选 `core`（49 项）、`full`（81 项）或 `maintenance`（84 项） |
| `--mailbox` / `CUBASE_BRIDGE_ROOT` | `%LOCALAPPDATA%\Cubase MCP\cubase-internals` | 本地通信邮箱目录（与 Cubase 使用同一 Windows 账户，避开同步盘或共享盘） |
| `--timeout` | `6.0` | 单次原生桥请求超时秒数 |
| `--media-root` | *（无）* | 授权的本地 WAV 采样目录（可重复指定） |
| `--sound-root` / `CUBASE_MCP_SOUND_ROOTS` | 标准 VST3 Presets 目录 | 供 `media_search` 与 `instrument_preset_load` 检索的额外音色目录（可重复指定） |
| `--state-dir` | 本地默认目录 | SQLite 持久写入恢复日志目录 |
| `--project-id` | *（无）* | 将宿主工具锁定到 `project_overview` 返回的特定工程会话 ID |
| `--project-output-root` | *（无）* | 授权的工程另存副本输出目录 |
| `--cubase-exe` / `CUBASE_EXE_PATH` | 自动探测 | 供 `cubase_launch` 使用的 `Cubase15.exe` 路径 |
| `--background-only` | `false` | 禁用可能弹出窗口的操作（`plugin_load`、`audio_import` 及旧式另存为） |
| `CUBASE_MCP_EMPTY_TEMPLATE` | `%LOCALAPPDATA%\Cubase MCP\templates\empty.cpr` | 供 `project_create` 使用的空白 `.cpr` 模板路径 |
| `CUBASE_MCP_SYNTH_HOST` | *（未设置）* | 指向本地构建的 `host.json`，用于启用离线 VST3 试听与 Init 建音色 |

</details>

## 贡献者

[**XDSK-Phase**](https://github.com/XDSK-Phase) 发起并维护 Cubase MCP。三方 AI 助手在开发中承担了不同的工作。

- **Gemini 4 Neon**（Google）提出了精简 MCP 工具清单的主要思路。
- **Claude**（Anthropic）承担了与 Cubase 互操作所需的大部分逆向分析工作。
- **GPT**（OpenAI，通过 ChatGPT 和 Codex）负责后续盲测、主体代码优化、项目构建和维护。

[项目贡献者名单与 AI 开发协助说明](CONTRIBUTORS.md#简体中文)

## 反馈

**你在哪一步还是得伸手去拿鼠标？** 欢迎用中文或英文[提一个 Issue](https://github.com/XDSK-Phase/cubase-mcp/issues/new/choose)，写下 Cubase 版本、你给助手的指令和实际结果。如果能用空白工程复现，附上简短步骤就更好了。它要是帮你省了时间，也欢迎点颗 Star。

公开反馈时请去掉个人路径、密钥、配置、日志、工程、商业预设和音频。

## 工作原理

本机 Python 服务通过 stdio 与 [MCP](https://modelcontextprotocol.io) 客户端通信。操作宿主时，请求经当前用户的本地通信目录传给 Cubase 进程内的 C++ 原生桥。详见[架构说明](docs/ARCHITECTURE.md)、[大型工程分段读取](docs/PAGING.md)和[已验证的工作流](docs/VALIDATION.md)。

- 只连接可信的本地客户端。MCP 服务和 Cubase 应使用同一 Windows 账户，通信目录请勿放在共享盘或云同步目录。
- 客户端可能将工程元数据、明确启用的截图或音频发送给模型服务商，请仅使用有权分享的素材。
- 通过 `project_overview` 和 `arrangement_read` 取得当前对象 ID，切换工程后重新获取。若写入超时或返回 `result_unknown`，先查看实际状态再决定是否重试。

**源码可供查阅与本地使用，项目整体未授予通用开源许可。** Cubase 和 VST 是 Steinberg Media Technologies GmbH 的商标。本项目独立开发，与 Steinberg、Yamaha 或所提及的插件厂商无隶属关系，也未获其背书。[完整声明](NOTICE.md)
