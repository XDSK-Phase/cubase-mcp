# 更新日志

[English](CHANGELOG.md) · **简体中文** · [升级与回退](docs/UPGRADE-2.0.md#中文升级说明) · [实测记录](docs/VALIDATION.md)

以下版本均适配 **Windows x64 的 Cubase Pro 15.0.30.287**。点击表内版本号可查看发布页或早期源码，点击下方各版本标题可对比上一版的改动。日期按 UTC 记录。

| 版本 | 主要变化 | `full` 工具数 | 公开版原生桥 ID |
| --- | --- | ---: | --- |
| [2.0.0][release-200] | 手动接管播放、安全保存、分轨续导 | 81 | `c503deea8bd70683` |
| [1.3.1][release-131] | 精简批量回执，按插件面板单位调参 | 81 | `580fc50bdfcf5aca` |
| [1.3.0][release-130] | 编辑合成器音色和 Kontakt 8 机架 | 81 | `186d9d44222d88f8` |
| [1.2.0][source-120] | 分页读取音频事件，按范围回听乐句 | 79 | `689a4d1f3a9c95d3` |
| [1.1.0][source-110] | 按所选通道导出分轨，批量复制音频事件 | 79 | `2fc1a94e68ecb847` |
| [1.0.0][source-100] | 首版源码，支持实机编辑和离线工具 | 79 | `f8be42bfab35e0c0` |

## [尚未发布][Unreleased]

### 修复

- [更正实测表的样本说明][correction]。增益编辑耗时中位数从 525.5 降至 189.5 毫秒，测的是同时修改 **5 个事件**。另一次大工程测试才是对 1,196 个事件批改增益和静音。

## [2.0.0] - 2026-12-26

**需要实机控制时，请同时更新 Python 客户端并重新编译原生桥。** 1.3 系列的桥可能把预卷和后卷时长误报为录音穿入、穿出位置。2.0 客户端遇到这类结果会返回 `punch_warning`。[查看升级步骤](docs/UPGRADE-2.0.md#中文升级说明)

### 修复

- 撤销一次 WAV 导入、移动另一个事件再保存，可能导致工程无法重新打开。修复后，沙盒工程可以重新打开，保留的事件与预期一致。
- 保存副本后，原工程仍会保留未保存标记。现在可以通过 `modified` 判断是否还有改动待保存，已有文件路径的工程也适用。

### 变更

- 批量操作期间，你可以手动播放、停止或移动光标。工具检测到接手后会放弃过期的走带命令，独立的音符和推子编辑仍可继续。
- `automation_edit` 默认只返回改动的点。需要整条曲线时可用 `receipt="full"`。批量修改时，可按点 ID 分别改时间、数值及支持的曲线形状。
- `project_history` 分开显示工程与 MixConsole 的历史。批次中断或回执丢失时，可用[回执诊断](docs/RECEIPTS.md)定位已完成的步骤。

### 新增

- `project_overview(brief=true)` 可跳过混音台和插入效果器清单。音符与控制器支持分页读取，同名 MIDI Part 可用 `track` 或 `part_at` 区分。
- [分轨导出](docs/INTERACTION.md)可用 `channel_limit` 指定本次导出多少个通道，在文件之间停下。用 `remaining_args` 接着导出剩余通道。单个文件渲染期间，窗口仍可能短暂停顿。
- 支持单独调整音频 Part 内可编辑事件的增益和静音。批量删除中途停止时，结果会列出哪些事件已删除、哪些还未提交。
- 插入效果器调序后，若返回了 `restore_order`，且机架仍与调序结果一致，可将它传给 `plugin_slot_control`，单独恢复这次移动前的顺序。
- [从初始音色起步][init]的功能在 1.3.1 发布后合入。无需建轨，在 [PatchDesk](docs/SYNTH.md) 中指定 `source="init"` 创建全新插件实例，再用 `against="init"` 对比改动前后的声音。

## [1.3.1] - 2026-12-17

### 新增

- 批量添加 MIDI 事件或执行 `cubase_batch` 时，可用 `receipt="ids"` 或 `"summary"` 精简返回内容，后续步骤仍能引用完整结果。
- 支持直接读取和设置 FX 返回轨的颜色。混音台读写声像都可用 `pan`，发送自动化可按界面上的第 1–8 路指定 `send_number`。
- 支持 `sci:C4` 等科学音高记号和 `1/8T` 等音乐时值。`project_save(mode="save")` 可原位保存，默认仍保存副本。

### 修复

- Serum 2.0.20 的包络预览和编辑按面板区分单位。ENV 1 的 Sustain 用 dB，ENV 2–4 用百分比。插件的绝对倍数 `display="0.65 X"` 与相对缩放 `factor` 分开处理。
- 首次从空闲 Hub 新建空白工程时，常规方式失败后可改用备用方式。

## [1.3.0] - 2026-12-17

### 新增

- [`synth_patch`](docs/SYNTH.md) 可检查、编辑和比较 Serum 2、Vital、Phase Plant、Spire 与 NEXUS 的音色。可选的合成器宿主支持隔离重载检查和试听。
- [`kontakt_rack`](docs/UPGRADE-1.3.md) 可为选中的 Kontakt 8 机架加载乐器、快照与 Multi，查看控制器并修改内部 MIDI 路由。
- 可选的 [Cubase Listen 扩展](extensions/codex-listen/README.md) 支持固定一段乐句，对两次回放匹配响度后做 A/B 对比。

### 变更

- `plugin_remove` 可用 `expected_plugin_id` 指定要移除的实例，防止误删槽位里刚换上的插件。原生桥在手动拖动时让出操作时间，读取音频详情时只检查目标事件。

## [1.2.0] - 2026-12-14

### 新增

- 可选监听扩展支持按范围截取指定乐句，播放回执晚到时也能取回目标片段。

### 变更

- `arrangement_read` 按页读取事件起止位置和事件自身的静音状态。`limit` 可以超过 128，可按 `next_offset` 继续翻页。
- 回执归档移至后台，减少播放和定位时的等待。

## [1.1.0] - 2026-12-14

### 新增

- 可按名称、当前选区或全部可用通道，调用 Cubase 原生分轨导出。导出过程保留原有静音和独奏设置，实际声音仍受现有路由影响。

### 变更

- 插件操作缩小轨道读取范围，音频事件成批复制，减少大工程中的重复扫描。
- 跨页读取插件参数时检查实例身份，识别读取途中发生的插件替换。

## [1.0.0] - 2026-12-14

### 新增

- 首份源码提供 Python stdio 服务、Windows 原生桥和可选监听扩展。`full` 工具覆盖工程、轨道、MIDI、音频、插件、自动化与混缩。
- 离线工具支持检查、拆分和合并标准 MIDI 文件，另附 Windows 构建与宿主兼容性检查。

---

本日志采用 [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) 的组织方式。1.0.0 至 1.2.0 为早期源码快照，采用包版本和提交日期。从 1.3.0 起采用 GitHub 的发布日期。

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
