# 更新日志

[English](CHANGELOG.md) · **简体中文** · [升级与回退](docs/UPGRADE-2.0.md#中文升级说明) · [实测记录](docs/VALIDATION.md)

以下版本均适配 **Windows x64 的 Cubase Pro 15.0.30.287**。**Cubase Pro 16.0.5.174**（`0.10.1`）更新日志见 [cubase16/CHANGELOG.zh-CN.md](cubase16/CHANGELOG.zh-CN.md)。点击表内版本号可查看发布页或早期源码，点击下方各版本标题可对比上一版的改动。日期按 UTC 记录。

| 版本 | 主要变化 | `full` 工具数 | 公开版原生桥 ID | 修复数 |
| --- | --- | ---: | --- | ---: |
| [2.0.0][release-200] | 手动接管播放、安全保存、分轨续导 | 81 | `c503deea8bd70683` | [11](#fixes-200) |
| [1.3.1][release-131] | 精简批量回执，按插件面板单位调参 | 81 | `580fc50bdfcf5aca` | [5](#fixes-131) |
| [1.3.0][release-130] | 编辑合成器音色和 Kontakt 8 机架 | 81 | `186d9d44222d88f8` | [3](#fixes-130) |
| [1.2.0][source-120] | 分页读取音频事件，按范围回听乐句 | 79 | `689a4d1f3a9c95d3` | [3](#fixes-120) |
| [1.1.0][source-110] | 按所选通道导出分轨，批量复制音频事件 | 79 | `2fc1a94e68ecb847` | [2](#fixes-110) |
| [1.0.0][source-100] | 首版源码，支持实机编辑和离线工具 | 79 | `f8be42bfab35e0c0` | — |

点击修复数可跳到对应版本。右键点击 `FIX-` 编号可复制单条链接。编号由本项目分配，独立于 GitHub Issue。修复归入首次收录它的公开版本。

依据栏链接到当时的测试、源码或记录。实测标签区分开发桥、候选版和发布桥。离线测试与模拟监听不需要运行 Cubase。

## [尚未发布][Unreleased]

### 修复

- [更正实测表的样本说明][correction]。增益编辑耗时中位数从 525.5 降至 189.5 毫秒，测的是同时修改 **5 个事件**。另一次大工程测试才是对 1,196 个事件批改增益和静音。

## [2.0.0] - 2026-12-26

**需要实机控制时，请同时更新 Python 客户端并重新编译原生桥。** [查看升级步骤](docs/UPGRADE-2.0.md#中文升级说明)

<a name="fixes-200"></a>

### 修复

| 编号 | 触发条件与表现 | 修复后的行为 | 依据 |
| --- | --- | --- | --- |
| <a name="fix-014"></a>[FIX-014](#fix-014) | **工程可能无法重开。** 导入第二个 WAV 后撤销导入，移动第一个事件再保存，可能损坏工程。 | 修复了撤销导入时的处理。沙盒工程可以重新打开，且只保留第一个事件。 | [候选版实测][proof-014] |
| <a name="fix-015"></a>[FIX-015](#fix-015) | **原文件可能漏存。** 保存副本后，原工程的未保存标记可能被清掉，关闭时不再提示。 | 副本保存后保留原工程的待保存状态。查看 `modified` 判断是否还有更改，空值表示未知。 | [候选版实测][proof-015] |
| <a name="fix-016"></a>[FIX-016](#fix-016) | 1.3.0 和 1.3.1 的原生桥会把预卷、后卷时长当成录音穿入、穿出位置。 | 2.0 桥读取实际穿入和穿出位置。仅升级客户端时，识别到这两版旧桥会返回 `punch_warning`。 | [回执回放][proof-016] |
| <a name="fix-017"></a>[FIX-017](#fix-017) | 批次中手动播放或跳转后，旧的停止指令可能打断新播放，或连带阻止无关编辑。 | 检测到手动接管后跳过过期走带指令。独立的读取、CC 和推子编辑仍可继续。 | [候选版实测][proof-017] · [离线测试][proof-017b] |
| <a name="fix-018"></a>[FIX-018](#fix-018) | 分批删除音频事件时，后续页被拒，回执可能漏报前面已删除的事件。 | 分列已删除、结果未定和未发送的目标。实测 55 个已删，75 个未发送，中途移动的事件保留了新位置。 | [发布桥实测][proof-018] · [离线测试][proof-018b] |
| <a name="fix-019"></a>[FIX-019](#fix-019) | 导出前停播，自动化读值随之变化，可能被误判为手动调节。 | 单独记录停播时的自动化读值变化。停稳后再推同一个推子，仍能识别为新操作。 | [离线测试][proof-019] |
| <a name="fix-020"></a>[FIX-020](#fix-020) | WAV 已完成，但恢复播放的回执丢失，调用方可能误以为文件也要重新导出。 | 保留文件的 `completed` 结果。恢复播放的状态和请求号单列在 `playback_resume`，不会自动重导。 | [离线测试][proof-020] |
| <a name="fix-021"></a>[FIX-021](#fix-021) | 删轨批次原有两步历史，Cubase 合成一步后，回执仍可能提示撤销两次。 | 撤销提示采用合并后的步数。`pre_fold_undo_steps` 仅记录合并前的数量。 | [离线测试][proof-021] |
| <a name="fix-022"></a>[FIX-022](#fix-022) | 插入链调序请求因顺序过期被拒，笼统的“未完成”提示无法说明有没有执行。 | 确认未提交时返回 `not_submitted`。十槽实测中，旧顺序被拒，随后仍可独立调整推子。 | [发布桥实测][proof-022] · [离线测试][proof-022b] |
| <a name="fix-023"></a>[FIX-023](#fix-023) | 重复 ID 会连带影响正常参数（见 [FIX-002](#fix-002)）。换音色时缺项的参数表还可能影响下次查询。 | 单独标出冲突 ID，其余有效参数仍可编辑。表不完整时不缓存，下次可重新读取。 | [离线测试][proof-023] |
| <a name="fix-024"></a>[FIX-024](#fix-024) | 界面编辑排队期间切换工程，操作可能落到其他工程。 | 受支持的编辑在排队和执行时核对工程。切换工程后放弃旧指令，已发送但回执丢失的指令不重发。 | [离线测试][proof-024] |

### 变更

- `automation_edit` 默认只返回改动的点。需要整条曲线时可用 `receipt="full"`。批量修改时，可按点 ID 分别改时间、数值及支持的曲线形状。
- `project_history` 分开显示工程与 MixConsole 的历史。批次中断或回执丢失时，可用[回执诊断](docs/RECEIPTS.md)定位已完成的步骤。

### 新增

- `project_overview(brief=true)` 可跳过混音台和插入效果器清单。音符与控制器支持分页读取，同名 MIDI Part 可用 `track` 或 `part_at` 区分。
- [分轨导出](docs/INTERACTION.md)可用 `channel_limit` 指定本次导出多少个通道，在文件之间停下。用 `remaining_args` 接着导出剩余通道。单个文件渲染期间，窗口仍可能短暂停顿。
- 支持单独调整音频 Part 内可编辑事件的增益和静音。
- 插入效果器调序后，若返回了 `restore_order`，且机架仍与调序结果一致，可将它传给 `plugin_slot_control`，单独恢复这次移动前的顺序。
- [从初始音色起步][init]的功能在 1.3.1 发布后合入。无需建轨，在 [PatchDesk](docs/SYNTH.md) 中指定 `source="init"` 创建全新插件实例，再用 `against="init"` 对比改动前后的声音。

## [1.3.1] - 2026-12-17

### 新增

- 批量添加 MIDI 事件或执行 `cubase_batch` 时，可用 `receipt="ids"` 或 `"summary"` 精简返回内容，后续步骤仍能引用完整结果。
- 发送自动化可按界面上的第 1–8 路指定 `send_number`。
- 支持 `sci:C4` 等科学音高记号和 `1/8T` 等音乐时值。`project_save(mode="save")` 可原位保存，默认仍保存副本。

<a name="fixes-131"></a>

### 修复

| 编号 | 触发条件与表现 | 修复后的行为 | 依据 |
| --- | --- | --- | --- |
| <a name="fix-009"></a>[FIX-009](#fix-009) | 首次使用时缺少可用的空白模板，创建工程可能失败。 | 优先查找专用模板，必要时可从空闲 Hub 创建空白工程。不会拿最近打开的作品当模板。 | [源码][proof-009] · [离线测试][proof-009b] |
| <a name="fix-010"></a>[FIX-010](#fix-010) | Serum 2.0.20 的 ENV 1 Sustain 填裸数 `14` 时，预演未提示越界，重载结果与预期不符。 | 预演会提示原始范围和面板单位。ENV 1 可填 `"-19 dB"`，ENV 2–4 可填 `{"display":"14%"}`。显式写文件时仍允许保留原值并附警告。 | [隔离插件][proof-010] · [离线测试][proof-010b] |
| <a name="fix-011"></a>[FIX-011](#fix-011) | 插件的绝对倍数 `display="0.65 X"` 可能被当成相对缩放而拒绝。 | 当前值为 1.50 倍时，指定显示值会设为 0.65 倍，`factor=0.65` 的目标值则是 0.975 倍。 | [开发桥实测][proof-011] · [离线测试][proof-011b] |
| <a name="fix-012"></a>[FIX-012](#fix-012) | FX 返回轨有有效 ID 和调色板索引，仍可能无法单独上色。 | 重建此版原生桥后，可按 ID 只改目标轨。同名的另一条 FX 轨及父文件夹保留原色。 | [开发桥实测][proof-012] |
| <a name="fix-013"></a>[FIX-013](#fix-013) | `mixer_edit` 接受 `pan`，但 `mixer_read` 拒绝同名字段。 | 读写都接受该名称，原有 `pan_normalized` 仍可用，数值范围保持 0–1。 | [离线测试][proof-013] |

## [1.3.0] - 2026-12-17

### 新增

- [`synth_patch`](docs/SYNTH.md) 可检查、编辑和比较 Serum 2、Vital、Phase Plant、Spire 与 NEXUS 的音色。可选的合成器宿主支持隔离重载检查和试听。
- [`kontakt_rack`](docs/UPGRADE-1.3.md) 可为选中的 Kontakt 8 机架加载乐器、快照与 Multi，查看控制器并修改内部 MIDI 路由。
- 可选的 [Cubase Listen 扩展](extensions/codex-listen/README.md) 支持固定一段乐句，对两次回放匹配响度后做 A/B 对比。

### 变更

- 原生桥在手动拖动时让出操作时间，读取音频详情时只检查目标事件。

<a name="fixes-130"></a>

### 修复

| 编号 | 触发条件与表现 | 修复后的行为 | 依据 |
| --- | --- | --- | --- |
| <a name="fix-006"></a>[FIX-006](#fix-006) | 请求直接返回两段音频时，第二次监听失败会让第一段也无法交付。 | 返回 `incomplete`。可安全交付的片段随结果返回，`delivered_indexes` 列出对应序号，不重播整轮。 | [模拟监听][proof-006] |
| <a name="fix-007"></a>[FIX-007](#fix-007) | 读取槽位后手动更换插件，待执行的移除指令可能指向新实例。 | 使用 `plugin_remove` 并传入 `expected_plugin_id` 时，原生桥在移除前核对实例，失配则保留新插件。 | [源码][proof-007] · [接口说明][proof-007b] |
| <a name="fix-008"></a>[FIX-008](#fix-008) | 读取音频事件详情时切换工程，批次中可能混入另一工程的数据。 | 逐项核对所属工程，拒绝归属冲突或不完整的结果。 | [离线测试][proof-008] |

## [1.2.0] - 2026-12-14

### 新增

- 可选监听扩展支持按范围截取指定乐句，播放回执晚到时也能取回目标片段。

### 变更

- `arrangement_read` 按页读取事件起止位置和事件自身的静音状态。`limit` 可以超过 128，可按 `next_offset` 继续翻页。
- 回执归档移至后台，减少播放和定位时的等待。

<a name="fixes-120"></a>

### 修复

| 编号 | 触发条件与表现 | 修复后的行为 | 依据 |
| --- | --- | --- | --- |
| <a name="fix-003"></a>[FIX-003](#fix-003) | 复制音频事件时，部分时间戳较长，512 个落点就可能超出单条消息的长度限制。 | 同时按字节数拆分。1,168 个落点的用例分成 512、503、153 三组，顺序保持不变。 | [离线测试][proof-003] |
| <a name="fix-004"></a>[FIX-004](#fix-004) | 同一批次内移动事件后，再查指定事件可能仍拿到旧起点。 | 按事件 ID 读取最新起点。若缺少事件自身的 `muted`，返回未知，避免把静音轨上的事件误判为已静音。 | [离线测试][proof-004] |
| <a name="fix-005"></a>[FIX-005](#fix-005) | 播放回执晚到时，取最新一段音频可能错过乐句开头。 | 按请求区间取回已捕获的音频，起点不随回执到达时间移动。 | [模拟监听][proof-005] |

## [1.1.0] - 2026-12-14

### 新增

- 可按名称、当前选区或全部可用通道，调用 Cubase 原生分轨导出。导出过程保留原有静音和独奏设置，实际声音仍受现有路由影响。

### 变更

- 插件操作缩小轨道读取范围，音频事件成批复制，减少大工程中的重复扫描。
- 跨页读取插件参数时检查实例身份，识别读取途中发生的插件替换。

<a name="fixes-110"></a>

### 修复

| 编号 | 触发条件与表现 | 修复后的行为 | 依据 |
| --- | --- | --- | --- |
| <a name="fix-001"></a>[FIX-001](#fix-001) | 提交音频复制后，回读中断会使已生成的副本难以追踪。 | 保留已返回的事件 ID，标明结果未定，不自动重试。 | [离线测试][proof-001] |
| <a name="fix-002"></a>[FIX-002](#fix-002) | 插件参数翻页时，总数变化或 ID 重复，拼出的列表可能不一致。 | 1.1.0 会拒绝合并有冲突的页面。2.0.0 对重复 ID 的处理见 [FIX-023](#fix-023)。 | [离线测试][proof-002] |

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
