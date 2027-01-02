# Cubase 16 MCP 更新日志

[English](CHANGELOG.md) · **简体中文** · [中文接入](QUICKSTART.zh-CN.md) · [实测覆盖表](COVERAGE.md) · [Cubase 15 更新日志](../CHANGELOG.zh-CN.md)

以下版本均适配 **Windows x64 上的 Cubase Pro 16.0.5.174**。升级时请同步更新 Python 客户端并从同一份源码重新编译 `CodexMultiBridge16.dll`。

| 版本 | 主要变化 | `full` 工具数 | 公开版原生桥 ID |
| --- | --- | ---: | --- |
| **1.1.0** | 钢琴卷帘窗真实选音高亮、移调/长度/音阶助手检查器偏好、双端扫弦完整控件、MIDI 清理/修剪/微移、音频包络保留与通道条自动化 | 84 | `8616039c55412bf4` |
| [1.0.0](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v1.0.0) | 原生整块复制、批量换样、12 类调制器、空轨混写、扫弦强度与文件响度 | 84 | `0faf5f148a65993d` |
| [0.10.3](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v0.10.3) | 切换固定速度和速度轨、预览 WAV 片段、导出提示、保留变调的交叉淡化与多工程切回 | 83 | `5ff8989da003d8b3` |
| [0.10.1](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v0.10.1) | 原生轨道预设保存/直载、表情映射工程导入与指派、编曲播放链原位改重复次数、含奏法单音表情修复、关闭/粘合稳定性与界面回执润色 | 83 | `7ef89d3d494ad27d` |
| [0.10.0](https://github.com/XDSK-Phase/cubase-mcp/releases/tag/cubase16-v0.10) | Cubase 16 首个公开源码版本（与 Cubase 15 共存） | 83 | `3c6be859ddf4a425` |

## [1.1.0] - 2027-01-02

**请同步升级 Python 客户端至 `1.1.0` 并重新编译原生桥 `CodexMultiBridge16.dll`（`build_id = 8616039c55412bf4`）。**

### 钢琴卷帘窗真实选音与检查器偏好

- **钢琴卷帘窗真实音符选区高亮（`project_select`）**：在已打开的钢琴卷帘窗内通过 `note_ids` 与 `note_action`（`replace` / `add` / `remove` / `toggle` / `clear` / `all` / `invert`）原生高亮选中 MIDI 音符，支持完整音符 ID 与 `add=true`，全程不新增撤销步（`history_unchanged=true`），未打开对应编辑器时安全拒绝，并可直接联动 `native_strum_settings` 等实时检查器操作。
- **完整移调检查器偏好（`midi_transform_notes(action="native_transpose_settings")`）**：在零音符改动、零撤销步前提下读写全部 9 项移调面板偏好：`semitones`、`use_range`、`use_scale_correction`、`top_note`、`bottom_note`、`key_note`（`0..11` 或 `C..B`）、`scale_number`、`old_ref_key_note`、`old_scale_number` 及实时 `scale_count`；区间整体上下移自动排序防夹紧，写入前拦截倒置边界。
- **长度检查器偏好（`midi_transform_notes(action="native_length_settings")`）**：读取 `legato_mode`、`legato_sliding`、`overlap`，并无痕切换 `legato_mode`（`history_unchanged=true`）；`legato_sliding` 与 `overlap` 严格只读以防误触 Cubase 音符编辑命令。
- **音阶助手偏好（`midi_transform_notes(action="native_scale_settings")`）**：在不量化音符的前提下读写钢琴卷帘窗音阶助手全部 7 项偏好：`root_key`（`0..11` 或 `C..B`）、`scale_number`、`show_scale_guides`、`snap_pitch_editing`、`snap_live_input`、`use_chord_track`（需工程含带事件的和弦轨）、`chord_track_mode`（`0..2`），并返回派生只读状态 `active` 与 `scale_count`。

### 双端扫弦、MIDI 编修、音频包络与通道条自动化

- **双端扫弦面板与无窗口扫弦（`midi_transform_notes`）**：打通起音/尾音独立开关（`start_enabled`/`end_enabled`）、两端斜率曲线、起音位置、固定尾端（`keep_end`）与最大展开间距（`max_spread`），摆脱界面点击依赖；关闭编辑器后也可将 `midi_read_notes` 返回的 `note_ids` 传给 `event_ids` 执行双端扫弦。
- **MIDI 音符编辑**支持用 `delete_identical_notes` 删除完全重复的音符，用 `trim_overlaps_same_pitch` 或 `trim_overlaps_by_onset` 缩短重叠音符。可以用 `event_ids` 指定修剪、微移或时值量化的对象。
- **音频音量包络与通道条自动化**：原生复制与切分音频事件时保留事件音量包络曲线；扩展自动化读写对通道条及乐器/插件参数轨的支持。

### 验证摘要

- **原生静态门禁**：全部 5 项门禁零违规通过（`raw-memory` 905 文件、`GrowIdIndex`、`stack-bounds`、`frames16` 0 违规、`inert16` 0 违规）。
- **离线单测**：72 / 72 项 Python 单元测试 + 11,130 组 C++ 选音规划与掩码用例全部通过。
- **Cubase Pro 16.0.5.174 实机验收**（`8616039c55412bf4`）。五组验证通过，覆盖七种选音方式和 Strum 选区读回、移调音域变化、长度偏好、含和弦事件的音阶助手联动，以及双端扫弦预演。七种选音操作均回报 `history_unchanged=true`。检查器各检查点的音符数量和音高保持不变。扫弦预演没有提交时值变化。

## [1.0.0] - 2027-01-02

### 编排与音频

- 增加 `project_copy_paste`。同一工程可以按编号复制，重复粘贴或选择新目标。`part_duplicate` 默认使用原生整块复制，保留踏板和单音表情。明确排除控制点时仍需重建事件。
- `audio_event_edit(action="replace_clip")` 可换单个事件、指定列表或共用同一剪辑的多处声音。每个鼓点也可用不同 WAV。较短素材可能使事件变短。修改共享片段会影响其关联副本。
- `midi_add_notes` 可以一起带上控制点。目标是空白 MIDI 轨时，会根据首尾时间建块。仅写 CC、弯音和压力时也可按轨定位。普通音符修改支持来自同一块的完整音符编号，无需打开编辑器。
- 键盘编辑器里的 `native_strum_settings` 可直接写入起音和尾音强度。实测独立窗口里选中两块的八个音，一次写入、一步撤回。下区多块没有取得这个控制器，尾音开关仍要在面板上启用。

### 调制、音色与交付

- 在音轨上加载 12 类调制器，编辑 Shaper 曲线、ModScripter 文本和逐步数值。可接收 MIDI、操作多条连接、挪动位置、复制设置。修复即时接通后下一条线白等的问题。模块改名、全部插件目标与任意脚本的实际运行结果未逐项验证。
- 调整已发布的 Kontakt 面板参数，精简批量面板读数。`track_preset` 说明轨道与通道的实际对应关系。声音槽名称不必等于可写的奏法。
- 主响度表支持首次按需准备。`measure_loudness=true` 直接测量已写好的 WAV。新增音频事件按编号读取、MIDI 和插件按列返回。保存回执说明编排区标记和整个工程的修改状态分别指什么。
- 修正 Windows 虚拟环境导致的 Codex 监听注册问题。专用入口可按请求把素材、核验的 WAV 或合成器试听送回模型，也支持批量音频。标准入口保持关闭。现有连接需重连，详情见[中文接入](QUICKSTART.zh-CN.md)。

五轮制作盲测实际评过 79 个工具，均分 9.29 / 10。加入工程管理补测后，84 个工具均分 9.32 / 10。共 363 次调用记录，计入批次入口与各个步骤。重复使用的工具先取各次评分均值，再让每件工具各占一份。未沿用上一版本的评分。

## [0.10.3] - 2027-01-01

> 0.10.3 的 `part_duplicate` 逐项复制 MIDI，可能漏掉单音表情。要在原块后面保留完整内容，可用 `part_edit` 的 `duplicate_shared`，再对返回的 `result_part_id` 用 `to_real_copy` 转独立。

配套升级客户端和原生桥。桥构建标识为 `5ff8989da003d8b3`。本次公开版也包含本地 0.10.2 的修正。

- `tempo_edit(action="set_mode", mode="fixed")` 选择固定速度，`mode="track"` 恢复跟随速度轨。可以把切换和写入 BPM 放进同一批次。原生读数明确时，`transport_read` 直接给出当前模式。
- 变调或拉伸后的两段音频可以建立交叉淡化。回执区分不相交、同一端已有淡化和目标不同轨等情况。解除时先只选中这一对事件。单次复制和多次复制都提供 `new_event_ids`。
- `media_search` 提供 WAV 的时长、采样率、声道与位深。`media_preview` 支持 `start_seconds`、`duration_seconds`、`gain_db`，只对预览副本生效。
- `midi_file_io(action="export_tracks")` 可以导出带 Cubase 奏法的轨道。`smf_transfer` 报告专用信息与时间取整，保留 CPR 以继续编辑单音表情和曲线。用 `smf_file_exchange(action="inspect", source_path=...)` 可查弯音、速度和拍号。
- `midi_routing_read(detail="summary")` 提供简表。音频路由读写均接受 `channel` 和 `target`。侧链连接汇总发送与接收状态。合成器回执分开说明另存文件和轨上写入。
- 指定关闭另一个工程时，`return_to_previous=true` 可在关闭完成或因未保存被拒后返回原工程。旧行为保留为默认。视图缩放分别报告宿主执行与刻度识别，无法读出标尺时不猜边界。
- 包含前期的选区与共享复制、中文预设路由、参数显示及侧链别名、空字符串参数、分轨队列反馈和 Vital 控件名称等修正。

五轮体验测试覆盖 83 个工具。累计操作清单见 [实测表](COVERAGE.md)。同一工具可能包含多种需要单独验证的操作。

## [0.10.1] - 2026-12-31

**请同步升级 Python 客户端至 `0.10.1` 并重新编译原生桥 `CodexMultiBridge16.dll`（`build_id = 7ef89d3d494ad27d`）。**

### 新增

- **原生轨道预设（`track_preset`）**：支持原生无窗口按 `.trackpreset` 文件直载（`action="load"`）以及单轨/多轨原生保存（`action="save"`），在直接调用、`--background-only` 与 `cubase_batch` 中行为一致；同名多副本可自动独立恢复内部编组输出（`restore_outputs=true`）。
- **原生表情映射导入与指派（`expression_map`）**：支持从本地 `.expressionmap` 文件直接导入当前工程映射池（`action="import_project"`），并对单轨、多轨或 `@selected` 执行首次指派、更换与解除（`action="assign"`）。
- **编曲播放链原位修改重复次数（`markers_edit`）**：支持按 `entry_id`（或 `{chain_id, entry, section_id, repeats}`）原位修改已有条目的循环次数，并支持一步原生撤销。
- **分轨队列停止后续文件（`audio_export_render`）**：多通道分轨打印中，可通过 `status_token` 与 `stop_remaining_args` 在当前文件完成后安全跳过后续尚未开始的文件。

### 修复

- **含奏法 MIDI 片段写入单音表情（`note_expression_edit`）**：修复在包含持续奏法（`MScoreEvent`，如 `Arco`）或歌词的片段上初始化、追加参数或编辑点时被 `event_class_without_pinned_tick_layout` 拒绝的阻断；写入后原音符、单音属性与持续方向完整保留。
- **工程关闭瞬态竞争误报（`project_close`）**：妥善处理关闭轮询期间的 `registry_changed_during_window_read` 与 `probe_requires_serving_thread_to_own_a_visible_host_window`，支持单工程与多工程可靠关闭且绝不重发关闭，同时严格保护未保存工程。
- **混合选区片段粘合（`parts_glue`）**：在当前选区存在普通位置标记或循环标记时可直接按给定片段 ID 一次完成粘合并一步撤销，不再要求手动点击空白处，并优化未识别非片段对象的报错说明。
- **建轨撤销历史归属（`project_history`）**：在 `undo_edit(scope="track_creation")` 补齐原生历史步目击登记，`project_history(request_id=...)` 现直接准确返回 `position="redo"` 与 `state_summary="undone_redoable_now"`（不再报 `unverified_owner`）。
- **中文等非 ASCII 界面保存的 `.trackpreset` 解析（`track_preset`）**：为 `track_preset_catalog.py` 增加受限的 HTML4 命名实体回退解析（严格保留 DTD 拒绝），修复中文界面 Cubase 16 保存的预设触发 `undefined entity` 导致预览与自动恢复内部输出失败的问题。
- **发送目标即时读回（`mixer_read`）**：`routing_set` 设置 Send 目标后可立即读出目标总线名称，不再受菜单勾选刷新延迟影响返回空值。
- **表情映射前池缺失与半批中断处理（`expression_map`）**：前池未读全时不再误将整个池计入 `added_maps`；多轨 `assign` 中途遇拒或忙状态时保留已完成项、失败原因与未执行项，未观测到历史时不虚构 `undo_steps=0`。
- **宿主进程退出状态观测**：优化正常退出判定，同时保留超时与既有回执语义。

### 体验与回执润色

- **`track_organize`**：`read_color` 明确区分自身覆盖（`track_override`）、继承父文件夹（`inherited_from_folder`）、祖先未核实与宿主默认色（`cubase_default`）并附 `track_name`；`show_used_automation` 等在无变化时返回 `status="no_change"`。
- **`note_expression_read`**：直接在值点暴露 `parameter_id`，单列不含容器节点的 `value_points` 数组与 `value_point_summary`。
- **`midi_routing_read` 与 `routing_read`**：新增顶部精简 `summary`（含解码端口名）并精简十六进制底层噪声；`routing_read` 前置 `send_state` 并移除冗余 `native_menu`。
- **`mixer_meters_read`**：未初始化主响度表明确返回 `meter_initialized: false, silent: null` 避免误判静音；非法组合给出三种可用模式指引。
- **`arrangement_read`、`project_select`、`project_view_range`、`cubase_command`**：过滤和弦/速度/拍号轨的无关 `children_unavailable` 噪声；对仅派发无读回或只读检查动作清晰标注 `selection_verified`、`visible_range_verified` 与 `checked_scopes`。

### 验证摘要

- 原 356 项操作基线（含 4 处账目修正）：**334 / 356** 盲测成功 + **10 / 356** 维护者补测成功（合计 **344 / 356 · 96.6%**）；其余 12 项如实分列为需界面（5）、条件未触发（6）与当前版本不支持（1）。
- 第一阶段新增原生能力（去重 7 项）：**7 / 7** 全部实机通过（3 盲测 + 4 补测）。
- 第 10 轮 `gpt-6.3-astra` 独立 API 盲测（4 组角色）：实调 64 / 83、实评 63 / 83、均分 **8.67 / 10**（详见 [COVERAGE.md](COVERAGE.md) 与 Release 附带的匿名 CSV/HTML）。
