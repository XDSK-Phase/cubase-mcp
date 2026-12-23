# Cubase MCP for Windows

[English](README.md) · **简体中文** · [离线试用](#离线试用) · [连接 Cubase](#连接-cubase) · [工具索引](docs/TOOLS.md) · [反馈](#反馈)

用 Claude、Codex、Cursor 或其他本地 MCP 客户端，在 **Cubase Pro 15** 里改 MIDI、调合成器音色、写混音自动化、导出分轨。选中一段，告诉助手想怎么改，然后按下播放，直接在原工程里听效果。

> 把选中的钢琴段落连同踏板一起复制到第 9 小节。只改副本，把 低于 C3 的音符力度都减 8，落点和时值别动。

![离线 MIDI 测试中的键盘、贝斯与延音踏板。第一组音符结束后 113 tick 才松开踏板，第 3 拍速度从 120 降到 104 BPM。](docs/midi-roundtrip.svg)

**手指离键后，踏板又踩了 113 tick。** 图里的[离线 MIDI 示例](scripts/midi_roundtrip.py)在第 480 tick 松键，第 593 tick 松踏板。你可以把它拆成单轨再合并，脚本会逐个比对 MIDI 事件，连松踏板的时机和第 3 拍的变速都会核对。

**连接真实工程**需要 Windows 10 或 11（x64）和指纹匹配的 `Cubase15.exe` **15.0.30.287**。原生桥需要自行编译。**离线试用 MIDI 和预设编辑**无需安装 Cubase 或原生桥。[检查兼容性](#连接-cubase) · [源码与使用说明](NOTICE.md)

## 写歌时可以怎么用

| 制作场景 | 可以这样告诉助手 |
| --- | --- |
| 弯音收得太早 | 把这段最后一个弯音点向后移 12 tick，其他点和音符都别动。 |
| 和弦里只想弯一个音 | 看一下这个乐器支持哪些 Note Expression 类型。如果能调音高，只给最后一个和弦的最高音加弯音。 |
| 只想让最后一个字带回声 | 第 8 小节最后一拍，把人声的发送 2 从 −26 dB 推到 −8 dB，第 9 小节一开始就收回去。 |
| 两只噪声门重名 | 把 Trigger 这条 MIDI 轨送到 Pad 的第 3 个插入槽里那只 Gate，Bass 上那只别动。 |
| 合成器的尾音太长 | 这份 Vital 预设的 ENV 1 Release 改成 85 ms，另存一份，保留原版。 |
| 给混音师交分轨 | 把 Kick 和 Snare 的第 1 至 8 小节分别导出成 24 位 WAV，保留我现在的静音和独奏设置。 |

[试试音色编辑和等响 A/B](#音色设计与试听) · [查看默认提供的 81 个工具](docs/TOOLS.md)

[分轨导出](docs/INTERACTION.md)会分别渲染指定的 Cubase 通道，原有的静音、独奏和路由仍会影响结果。如果想在工程里直接得到一条新的音频轨，可以用 **Render in Place（就地渲染）**。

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

Claude Desktop 和 Cursor 等支持 `mcpServers` 的客户端使用 JSON。Codex 用户可把 TOML 配置合并到 `~/.codex/config.toml`。同一时间，请只用一个 MCP 服务实例控制同一个 Cubase 会话。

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

## 音色设计与试听

用 [synth_patch](docs/SYNTH.md) 查看和局部修改 Serum 2、Vital、Phase Plant、Spire 和 NEXUS 支持的预设。[Kontakt 8](docs/UPGRADE-1.3.md) 另有机架、快照和路由操作。

如果想试听，可以用自己的 [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) 编译下面两个可选扩展。两者默认都关闭。

- [离线合成器宿主](extensions/synth-host/README.md)在独立进程中加载已安装的 VST3 插件，支持从 Init 开始做音色、重载检查和等响 A/B 试听。
- [Cubase Listen](extensions/codex-listen/README.md)通过单独的入口和明确启用的 VST3 监听插件，截取工程总线上的一段音频。

装好并开启 Cubase Listen 之后，可以试试这句。

> 先把混音的第 9 至 12 小节录成 A。等我改完再把同一段录成 B，匹配响度后让我对比一下。

## 反馈

**你在哪一步还是得伸手去拿鼠标？** 欢迎用中文或英文[提一个 Issue](https://github.com/XDSK-Phase/cubase-mcp/issues/new/choose)，写下 Cubase 版本、你给助手的指令和实际结果。如果能用空白工程复现，附上简短步骤就更好了。它要是帮你省了时间，也欢迎点颗 Star。

公开反馈时请去掉个人路径、密钥、配置、日志、工程、商业预设和音频。

## 工作原理

本机 Python 服务通过 stdio 与 [MCP](https://modelcontextprotocol.io) 客户端通信。操作宿主时，请求经当前用户的本地通信目录传给 Cubase 进程内的 C++ 原生桥。详见[架构说明](docs/ARCHITECTURE.md)、[大型工程分段读取](docs/PAGING.md)和[已验证的工作流](docs/VALIDATION.md)。

- 只连接可信的本地客户端。MCP 服务和 Cubase 应使用同一 Windows 账户，通信目录请勿放在共享盘或云同步目录。
- 客户端可能将工程元数据、明确启用的截图或音频发送给模型服务商，请仅使用有权分享的素材。
- 通过 `project_overview` 和 `arrangement_read` 取得当前对象 ID，切换工程后重新获取。若写入超时或返回 `result_unknown`，先查看实际状态再决定是否重试。

**源码可供查阅与本地使用，项目整体未授予通用开源许可。** Cubase 和 VST 是 Steinberg Media Technologies GmbH 的商标。本项目独立开发，与 Steinberg、Yamaha 或所提及的插件厂商无隶属关系，也未获其背书。[完整声明](NOTICE.md)
