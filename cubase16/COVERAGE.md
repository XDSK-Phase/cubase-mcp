# Cubase 16 MCP 0.10.1 可以做什么？

[中文安装](QUICKSTART.zh-CN.md) · [English quick start](QUICKSTART.md) · [返回版本目录](README.md)

**原 356 项标准操作表：盲测完成 334 / 356（93.8%），维护者补测完成 10 项，合计 344 / 356（96.6%）。** 其余 12 项明确分列为：需界面操作或界面状态 5 项、条件未触发 6 项、当前版本不支持 1 项。另外，0.10.1 第一阶段新增 **7 项**独立原生能力（去重计数：3 项盲测完成、4 项补测完成，7/7 均已实机通过）。

**Windows x64 · Cubase Pro 16.0.5.174 (Client 0.10.1 · Bridge `7ef89d3d494ad27d`).** Across ten validation rounds including four fresh GPT-6.3 Astra blind API sessions on 0.10.1, cumulative baseline coverage reached **334/356** blind-passed + **10/356** maintainer-verified (**344/356 = 96.6%**), with the remaining 12 items broken down transparently into UI-dependent (5), conditional/untriggered (6), and unsupported on Cubase 16 (1). Seven deduplicated new Phase-1 native capabilities (native `.trackpreset` save & headless direct file load, Expression Map project import/assign/replace/unassign, and stopping remaining queued stems) are tracked separately below and all 7/7 passed live checks.

## 读表方法

- **盲测成功**：全新独立会话仅凭公开指南、可见工具清单与临时素材自行决定调用与参数，按真实回执核验。重复成功只计一次；补测与修复不回改盲测评分。
- **补测成功**：由维护者在临时副本上实机定向验证通过，单独核算不计入盲测数。
- **需界面状态 / 需界面操作**：需要特定 Cubase/插件界面处于打开、初始化或人工拖拽状态（如键盘编辑器原生扫弦、主响度表初始化、Kontakt 自动化拖拽、副本编辑器人工调参）。
- **条件未触发**：仅在特定前提（如真实待处理回执、旧 MediaBay 异步任务、已绑定槽位）下触发；测试不人为制造异常。
- **不支持**：当前 Cubase 16 版本未开放该写入能力（如固定速度模式写入，请使用 `tempo_edit(action="set_tempo")`）。
- **只读与写入区分**：原 356 项中含 **75** 项只读观测与 **281** 项写入/控制操作。标准 `full` 配置提供 83 个工具（专属实时监听扩展默认关闭，未计入此表）。

## 按用途汇总（原 356 项基线）

| 用途 | 总项 | 盲测成功 | 补测成功 | 需界面 | 条件未触发 | 不支持 |
|---|---:|---:|---:|---:|---:|---:|
| [工程、播放与选区](#area-1) | 55 | 51 | 3 | 0 | 1 | 0 |
| [节拍与歌曲结构](#area-2) | 32 | 31 | 0 | 0 | 0 | 1 |
| [轨道、文件夹与乐器叠层](#area-3) | 34 | 34 | 0 | 0 | 0 | 0 |
| [乐句与共享副本](#area-4) | 16 | 16 | 0 | 0 | 0 | 0 |
| [写音符与控制演奏](#area-5) | 63 | 60 | 1 | 2 | 0 | 0 |
| [录音、采样与剪辑](#area-6) | 23 | 23 | 0 | 0 | 0 | 0 |
| [混音、音量与接线](#area-7) | 37 | 35 | 1 | 1 | 0 | 0 |
| [乐器、效果器与侧链](#area-8) | 33 | 33 | 0 | 0 | 0 | 0 |
| [让旋钮跟着歌曲变化](#area-9) | 13 | 13 | 0 | 0 | 0 | 0 |
| [音色制作与采样乐器](#area-10) | 40 | 29 | 5 | 2 | 4 | 0 |
| [导出、试听与核对文件](#area-11) | 10 | 9 | 0 | 0 | 1 | 0 |
| **合计** | **356** | **334** | **10** | **5** | **6** | **1** |

## 0.10.1 第一阶段新增原生能力（独立去重，不计入原 356 项）

| 编号 | 类别 | 新增能力 | 实测结果 | 说明 | 查找线索 |
|---|---|---|---|---|---|
| N1 | 轨道预设与复用 | 原生保存单轨/多轨预设文件（.trackpreset） | 盲测成功 | 原生无窗口保存单轨或多轨 .trackpreset 文件（含中文环境实体兼容），支持显式轨道或选中轨道。 | `track_preset.save` |
| N2 | 轨道预设与复用 | 原生无窗口文件直载轨道预设（含后台与批处理一致） | 补测成功 | 按 .trackpreset 路径无窗口直载，在 --background-only 与批处理中行为一致，自动区分同名副本。 | `track_preset.load_direct_native` |
| N3 | 表情映射 | 从 .expressionmap 文件导入映射至当前工程池 | 盲测成功 | 从本地 .expressionmap 文件原生导入当前工程映射池，并返回新增映射信息。 | `expression_map.import_project` |
| N4 | 表情映射 | 将工程池中的表情映射指派给 MIDI / 乐器轨 | 盲测成功 | 将工程映射池中的映射原生指派给单轨、多轨或选中轨道，指派后立即可写奏法。 | `expression_map.assign` |
| N5 | 表情映射 | 在轨道上更换已指派的表情映射 | 补测成功 | 将已绑定映射的轨道原位切换为工程内的另一个表情映射。 | `expression_map.replace_assignment` |
| N6 | 表情映射 | 解除轨道的表情映射绑定（unassign） | 补测成功 | 清空指定轨道的表情映射绑定并读回确认。 | `expression_map.unassign` |
| N7 | 导出与交付 | 多通道分轨打印中安全停止后续未开始文件 | 补测成功 | 在多通道分轨导出队列中，允许于当前文件完成后安全停止后续尚未开始的分轨文件。 | `audio_export_render.stop_remaining_stems` |

## 第 10 轮 API 盲测体验摘要（0.10.1）

四位独立 `gpt-6.3-astra` 测试者分别负责「搭建与编排」「演奏」「音色与复用」「混音和交付」，在临时副本上完成 8–16 小节实机制作，共实际调用 **64 / 83** 个工具、评定 **63** 个已用工具（未用工具留空），逐项盲测均分 **8.67 / 10**（各角色：搭建与编排 8.93、演奏 8.79、音色与复用 8.77、混音和交付 8.81）。

- **已验证的关键修复**：含 `Staccato`/`Arco` 奏法的 MIDI 片段现可直接写入多参数 Note Expression（`note_expression_edit` 7.0→8.0）；含普通/循环标记混合选区时 `parts_glue` 可一次粘合并一步撤销（3.5→8.0）；`project_close` 修复关闭瞬态竞争并支持多工程关闭（5.5→9.0）；`project_history` 撤销建轨后准确报告 `redo` / `undone_redoable_now`（7.5→9.0）；`track_organize` 区分颜色覆盖/文件夹继承/默认色并实证折叠自动化展开（7.5→9.5）；`markers_edit` 原生打通编曲播放链原位修改重复次数（9.0）；`midi_routing_read` 新增端口名精简摘要（8.0→9.0）；`mixer_meters_read` 区分未初始化主表与静音（8.0→8.5）。
- **盲测现场发现并立即修复**：第 3 位测试者在中文界面 Cubase 16 保存 `.trackpreset` 时触发 HTML 命名实体 XML 解析失败，导致当轮 `track_preset` 评 5.0；该问题已在 0.10.1 正式版修复并通过双副本同名预设自动路由恢复实机复验（保留盲测原分）。
- **已知边界**：含原生持续奏法（`MScoreEvent`）的片段直接调用 `midi_file_io(export_tracks)` 导出标准 SMF 时会保守拒绝非 SMF 事件；Cubase 16 暂不支持固定速度模式写入（请用 `tempo_edit(action="set_tempo")`）；实时主响度表需先在 Cubase 右侧面板初始化（离线整段测量请用 `range_loudness`）。

## 每项操作明细（原 356 项基线）

<a id="area-1"></a>

### 1. 工程、播放与选区

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 1 | 检查连到哪一版 Cubase | 只读 | 盲测成功 | 第 1–8 轮 |  | `cubase_status` |
| 2 | 启动 Cubase 并连接 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 从未运行状态连到指定版本。 | `cubase_launch` |
| 3 | 建一份新工程 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_create.create` |
| 4 | 列出可用模板 | 只读 | 盲测成功 | 第 1–8 轮 |  | `project_create.templates` |
| 5 | 打开指定工程 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_switch.open` |
| 6 | 改用已打开的另一份工程 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_switch.switch` |
| 7 | 保存工程 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_save.save` |
| 8 | 另存一份副本 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 只给名称时会使用配置的工程输出目录。 | `project_save.save_copy` |
| 9 | 单独保留一份自动备份 | 写入/控制 | 补测成功 | 补测 | 用早前测试工程的真实自动备份生成独立恢复副本，未重开。 | `project_save.preserve_auto_save` |
| 10 | 关掉当前工程 | 写入/控制 | 盲测成功 | 第 6、10 轮 | 安全关闭当前工程并确认目标文档消失，保护未保存更改，支持多工程逐一关闭。 | `project_close.close` |
| 11 | 让 Cubase 正常退出 | 写入/控制 | 补测成功 | 补测 | 由维护者在测试工程收尾时确认。 | `project_close.quit` |
| 12 | 一眼看清轨道和片段 | 只读 | 盲测成功 | 第 1–8 轮 | 路径表示已有文件。是否有修改另看 modified。 | `project_overview` |
| 13 | 查片段和素材的起止位置 | 只读 | 盲测成功 | 第 1–8 轮 |  | `arrangement_read` |
| 14 | 查工程和混音台的撤销记录 | 只读 | 盲测成功 | 第 6、10 轮 | 查询工程与混音台历史，明确给出可撤销、已撤销可重做与归属状态。 | `project_history.read` |
| 15 | 对比两次观察并报告变化 | 只读 | 盲测成功 | 第 1–8、10 轮 | 对比两次历史观测并报告实际变化（修正至有效变化样本）。 | `project_history.watch` |
| 16 | 把窗口缩放到某段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_view_range.range` |
| 17 | 让时间线缩放到整首歌 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 实测缩放有变化。屏幕左边界未逐像素核实。 | `project_view_range.full` |
| 18 | 看播放头在哪、是否在播放 | 只读 | 盲测成功 | 第 1–8 轮 |  | `transport_read` |
| 19 | 播放 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.play` |
| 20 | 暂停或停止 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.stop` |
| 21 | 启动录音 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 用内部编组测试启停。未确认形成可用录音，也没接麦克风。 | `transport_control.record` |
| 22 | 回到开头 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.return_to_zero` |
| 23 | 前进一小节 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.step_bar_forward` |
| 24 | 后退一小节 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.step_bar_back` |
| 25 | 到末尾 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.goto_end` |
| 26 | 跳到左定位点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.to_left_locator` |
| 27 | 跳到右定位点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.to_right_locator` |
| 28 | 跳到下一个标记 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.locate_next_marker` |
| 29 | 跳到上一个标记 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.locate_prev_marker` |
| 30 | 按编号跳转 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.locate_marker` |
| 31 | 切换循环 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.toggle_cycle` |
| 32 | 开关节拍器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.toggle_metronome` |
| 33 | 定位到小节或秒 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.set_position` |
| 34 | 设置循环左右边界 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `transport_control.set_locators` |
| 35 | 选中轨道 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_select.tracks` |
| 36 | 在原选择上加选 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_select.add` |
| 37 | 选中音符片段 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 实机读回的两段正是指定的两段。 | `project_select.parts` |
| 38 | 选中音频片段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `project_select.audio_events` |
| 39 | 选中装有多个声音片段的组合 | 写入/控制 | 补测成功 | 补测 | 按 ID 选中 Audio Part 并读回确认选中状态。 | `project_select.audio_parts` |
| 40 | 单独框选一段时间 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 可见第 5 至第 7 小节选区。工具本身没有返回位置确认，另看工程画面核实。 | `project_select.time_range` |
| 41 | 插入空白，把后面的声音向后推 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 在 88 秒处插入 2 秒，尾端从 96 秒移到 98 秒。 | `project_select.insert_silence` |
| 42 | 在选区两头切开 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 原来 60–70 秒的一段变成三段，切口在 62 秒和 66 秒。 | `project_select.split_range` |
| 43 | 按选区裁剪 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 原段 74–84 秒，裁后 76–80 秒。 | `project_select.crop_range` |
| 44 | 查看还在等待处理的编辑回执 | 只读 | 盲测成功 | 第 1–8 轮 | 只列支持的待处理回执，本次列表为空。 | `cubase_command.list` |
| 45 | 处理一条待确认的编辑回执 | 写入/控制 | 条件未触发 | — | 仅当存在真实待确认回执时触发，本轮未人为制造异常。 | `cubase_command.run` |
| 46 | 一次完成多步操作 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `cubase_batch.run` |
| 47 | 让后一步直接用上一步的结果 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `cubase_batch.reuse` |
| 48 | 把几次改动合成一步撤销 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 看具体批次的撤销记录。部分操作会各占一步。 | `cubase_batch.fold` |
| 49 | 撤销工程操作 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `undo_edit.project_undo` |
| 50 | 重做工程操作 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `undo_edit.project_redo` |
| 51 | 撤销推子操作 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 推子从 −7.5 dB 回到 0 dB。 | `undo_edit.mixer_undo` |
| 52 | 重做推子操作 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 重做后回到 −7.5 dB。 | `undo_edit.mixer_redo` |
| 53 | 按指定回执撤销一批修改 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 四个音和一条控制记录一起提交。 | `undo_edit.midi_batch` |
| 54 | 撤销建轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `undo_edit.track_creation` |
| 55 | 撤销删轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `undo_edit.track_removal` |

<a id="area-2"></a>

### 2. 节拍与歌曲结构

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 56 | 改速度 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tempo_edit.set_tempo` |
| 57 | 设置固定速度 | 写入/控制 | 不支持 | — | Cubase 16 暂不支持固定速度模式写入；单节点速度轨请改用 set_tempo。 | `tempo_edit.set_fixed_tempo` |
| 58 | 加变速点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tempo_edit.add_node` |
| 59 | 改变速点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tempo_edit.edit_node` |
| 60 | 删变速点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tempo_edit.delete_node` |
| 61 | 添加拍号变化 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `time_signature_edit.add` |
| 62 | 改拍号 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `time_signature_edit.edit` |
| 63 | 去掉一次变拍 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `time_signature_edit.delete` |
| 64 | 读和弦进行 | 只读 | 盲测成功 | 第 1–8 轮 |  | `chords_edit.read` |
| 65 | 添加和弦 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `chords_edit.add` |
| 66 | 移除和弦 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `chords_edit.remove` |
| 67 | 替换和弦 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `chords_edit.replace` |
| 68 | 查哪些轨道跟着和弦走 | 只读 | 盲测成功 | 第 1–8 轮 |  | `chords_edit.read_followers` |
| 69 | 设置跟随和弦的声部 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `chords_edit.set_follow` |
| 70 | 查单点标记 | 只读 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.position.read` |
| 71 | 打一个定位标记 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.position.create` |
| 72 | 改定位标记 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.position.edit` |
| 73 | 删定位标记 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.position.delete` |
| 74 | 查循环标记 | 只读 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.cycle.read` |
| 75 | 标出一段循环 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.cycle.create` |
| 76 | 调整循环段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.cycle.edit` |
| 77 | 删循环标记 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.cycle.delete` |
| 78 | 看各段范围 | 只读 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger.read` |
| 79 | 划分主歌和副歌 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger.create` |
| 80 | 改段名或边界 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger.edit` |
| 81 | 删掉源段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger.delete` |
| 82 | 查看各段播放顺序 | 只读 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger_chain.read` |
| 83 | 把段落加到播放列表 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger_chain.append` |
| 84 | 复制播放条目并保留次数 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger_chain.copy` |
| 85 | 改变一段的循环播放次数 | 写入/控制 | 盲测成功 | 第 10 轮 | 直接按 entry_id 原位修改编曲播放链已有条目的重复次数，并支持一步原生撤销。 | `markers_edit.arranger_chain.repeats` |
| 86 | 只换播放顺序 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `markers_edit.arranger_chain.move` |
| 87 | 只移除某一次播放 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 移除播放列表中的引用，保留原来的段落。 | `markers_edit.arranger_chain.delete` |

<a id="area-3"></a>

### 3. 轨道、文件夹与乐器叠层

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 88 | 建音符轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.midi` |
| 89 | 建音频轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.audio` |
| 90 | 建乐器轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.instrument` |
| 91 | 建文件夹 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.folder` |
| 92 | 建编组总线 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.group` |
| 93 | 建效果返回轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.fx` |
| 94 | 建标记轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.marker` |
| 95 | 建采样器轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.sampler` |
| 96 | 建鼓轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.drum` |
| 97 | 建编曲轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.arranger` |
| 98 | 建和弦轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_create.chord` |
| 99 | 改轨道名 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_rename` |
| 100 | 删除指定轨道 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_delete` |
| 101 | 把几条轨道打包进新文件夹 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `tracks_group_to_folder` |
| 102 | 看单声道或立体声 | 只读 | 盲测成功 | 第 1–8 轮 |  | `track_organize.read_channel_configuration` |
| 103 | 切换单声道和立体声 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.set_channel_configuration` |
| 104 | 看工程调色板 | 只读 | 盲测成功 | 第 1–8 轮 |  | `track_organize.read_palette` |
| 105 | 看轨道当前颜色 | 只读 | 盲测成功 | 第 1–8 轮 |  | `track_organize.read_color` |
| 106 | 给轨道上色 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.set_color` |
| 107 | 移入或移出文件夹 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.move_to_folder` |
| 108 | 改变轨道顺序 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.reorder` |
| 109 | 展开文件夹 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.expand_folder` |
| 110 | 收起文件夹 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.collapse_folder` |
| 111 | 显示用过的自动化 | 写入/控制 | 盲测成功 | 第 10 轮 | 在有真实自动化点的折叠轨道上实测展开，不修改点值与读写开关。 | `track_organize.show_used_automation` |
| 112 | 展开轨道的自动化 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.expand_automation` |
| 113 | 收起自动化 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.collapse_automation` |
| 114 | 列出轨道版本 | 只读 | 盲测成功 | 第 1–8 轮 |  | `track_organize.read_versions` |
| 115 | 建空白轨道版本 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.new_version` |
| 116 | 复制当前版本 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.duplicate_version` |
| 117 | 回上一个版本 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.previous_version` |
| 118 | 到下一个版本 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.next_version` |
| 119 | 整轨复制 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.duplicate_tracks` |
| 120 | 把多件乐器叠在一起演奏 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `track_organize.move_to_new_stack` |
| 121 | 设置各层的琴键范围、力度或移调 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 确认设置已存入。各层的发声效果仍要按乐器分别判断。 | `track_organize.set_layer_filters` |

<a id="area-4"></a>

### 4. 乐句与共享副本

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 122 | 新建一段空白乐句 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_create` |
| 123 | 独立复制乐句和控制点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_duplicate` |
| 124 | 移动整段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_edit.move` |
| 125 | 改左边界 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_edit.resize_left` |
| 126 | 调整乐句右边界和内容 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_edit.resize_right` |
| 127 | 普通裁剪右边界 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_edit.resize_right_normal` |
| 128 | 保留外框、挪动里面的音符 | 写入/控制 | 盲测成功 | 第 2、10 轮 | 按片段 ID 一次完成粘合并支持一步撤销，存在普通标记/循环标记选区时无需先手动点空白。 | `part_edit.slip` |
| 129 | 从左端拉伸 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_edit.stretch_left` |
| 130 | 从右端拉伸 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_edit.stretch_right` |
| 131 | 一分为二 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `part_edit.split` |
| 132 | 复制成会同步变化的乐句 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 给原句补一个音，两边都变成六个音。 | `part_edit.duplicate_shared` |
| 133 | 解除共享、独立修改 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 解除后只改副本，原句尾音仍是 71，副本是 67。 | `part_edit.to_real_copy` |
| 134 | 一批乐句一起挪 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `parts_batch_move.move` |
| 135 | 一批乐句只移动内容 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `parts_batch_move.slip` |
| 136 | 把几段乐句粘起来 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 混合选区会挡住胶合。按说明点击空白处，再按原 ID 指定同两块，实测已合成一块。 | `parts_glue` |
| 137 | 删除指定乐句 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `parts_delete` |

<a id="area-5"></a>

### 5. 写音符与控制演奏

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 138 | 看音符、位置和力度 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_notes.read` |
| 139 | 查看歌词和乐谱上的演奏标记 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_notes.score` |
| 140 | 看哪些乐句共用音符 | 只读 | 盲测成功 | 第 1–8 轮 | 同时读到了共享的两个乐句。 | `midi_read_notes.shared` |
| 141 | 按指定节奏或和弦写入乐句 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_compose.generate` |
| 142 | 只预演不写入 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_compose.preview` |
| 143 | 写入多颗音符 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_add_notes.add` |
| 144 | 指定新音符的松键力度 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 这里测的是新音。已有音单独改松键力度还有例外。 | `midi_add_notes.release` |
| 145 | 改音高、时间或力度 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_edit_notes.edit` |
| 146 | 直接替换某颗音的歌词 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_edit_notes.lyrics` |
| 147 | 让音符靠近节拍线 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.quantize` |
| 148 | 整体移调 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.transpose` |
| 149 | 成比例改力度 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.velocity_scale` |
| 150 | 渐强或渐弱 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.velocity_ramp` |
| 151 | 给时间力度加微小变化 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.humanize` |
| 152 | 让相邻音连起来 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.legato` |
| 153 | 改成同一音长 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.fixed_length` |
| 154 | 成比例伸缩音长 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_transform_notes.scale_length` |
| 155 | 把同时按下的音错开 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 将和弦里的音依次错开。原生扫弦开关另列。 | `midi_transform_notes.strum` |
| 156 | 添加可调的原生扫弦 | 写入/控制 | 需界面状态 | — | 需要当前打开的键盘编辑器及音符选区；无窗口扫弦请改用 strum 动作。 | `midi_transform_notes.native_strum_apply` |
| 157 | 重置原生扫弦 | 写入/控制 | 需界面状态 | — | 需要当前打开的键盘编辑器及音符选区。 | `midi_transform_notes.native_strum_reset` |
| 158 | 删除指定音符或控制点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_delete_events` |
| 159 | 改音符或事件的发送通道 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_set_event_channels` |
| 160 | 读踏板和表情等控制点 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_controls` |
| 161 | 画控制器点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_add_controls.add` |
| 162 | 一次画渐变线 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_add_controls.ramp` |
| 163 | 单独改指定控制点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_edit_controls.edit` |
| 164 | 整段调整控制值 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_edit_controls.scale` |
| 165 | 减少密集的控制点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_edit_controls.thin` |
| 166 | 读取弯音 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_lanes.pitch_bend` |
| 167 | 读取音色切换 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_lanes.program_change` |
| 168 | 读取整通道按压 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_lanes.channel_pressure` |
| 169 | 读取单音按压 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_lanes.poly_pressure` |
| 170 | 读取设备专用消息 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_read_lanes.sysex` |
| 171 | 写入弯音 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_add_lane_points.pitch_bend` |
| 172 | 写入音色切换 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_add_lane_points.program_change` |
| 173 | 写入整通道按压 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_add_lane_points.channel_pressure` |
| 174 | 写入单音按压 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_add_lane_points.poly_pressure` |
| 175 | 按事件更改弯音或压力等控制 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_edit_lane_points.edit` |
| 176 | 改设备专用消息 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_edit_lane_points.sysex` |
| 177 | 读单个音符的表情曲线 | 只读 | 盲测成功 | 第 1–8 轮 |  | `note_expression_read` |
| 178 | 给音符建表情曲线 | 写入/控制 | 盲测成功 | 第 3、10 轮 | 在含奏法与持续方向的 MIDI 片段上初始化单音表情，保留已有奏法与其他音符。 | `note_expression_edit.initialize` |
| 179 | 增加一条表情参数 | 写入/控制 | 盲测成功 | 第 10 轮 | 在已含奏法的片段上为同一音符追加第二条单音表情参数，原奏法与其他音符完整保留。 | `note_expression_edit.add_parameter` |
| 180 | 添加表情点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `note_expression_edit.add_points` |
| 181 | 修改表情点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `note_expression_edit.edit_points` |
| 182 | 删除表情点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `note_expression_edit.delete_points` |
| 183 | 读奏法映射文件 | 只读 | 盲测成功 | 第 1–8 轮 |  | `expression_map.read` |
| 184 | 预览补偿变化 | 只读 | 盲测成功 | 第 1–8 轮 |  | `expression_map.preview` |
| 185 | 修改映射文件 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 改完另存映射文件，再读回核对。 | `expression_map.edit` |
| 186 | 查询映射设置窗口 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `expression_map.setup_state` |
| 187 | 打开映射设置 | 写入/控制 | 补测成功 | 补测 | 打开表情映射设置窗口并核对窗口状态；若已打开则安全保留现有窗口。 | `expression_map.open_setup` |
| 188 | 查轨道正在用的映射 | 只读 | 盲测成功 | 第 1–8 轮 | 只读当前指派。更换轨道映射另行处理。 | `expression_map.read_track` |
| 189 | 查工程含有哪些映射 | 只读 | 盲测成功 | 第 1–8 轮 |  | `expression_map.read_project` |
| 190 | 给一颗音加演奏记号 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `expression_map.note_add` |
| 191 | 移除一颗音的演奏记号 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `expression_map.note_remove` |
| 192 | 加入持续奏法 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 可在某个位置切换奏法并保持。 | `expression_map.dir_add` |
| 193 | 移动奏法切换位置 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `expression_map.dir_move` |
| 194 | 去掉持续奏法 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `expression_map.dir_remove` |
| 195 | 导出一个乐句 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_file_io.export_part` |
| 196 | 导出多轨音符文件 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 同一个 MIDI 文件里保留多条轨。 | `midi_file_io.export_tracks` |
| 197 | 导入到乐句 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_file_io.import_into_part` |
| 198 | 分析标准音符文件 | 只读 | 盲测成功 | 第 1–8 轮 |  | `smf_file_exchange.inspect` |
| 199 | 按轨拆开音符文件 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `smf_file_exchange.split` |
| 200 | 把多轨合成一个音符文件 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `smf_file_exchange.bundle` |

<a id="area-6"></a>

### 6. 录音、采样与剪辑

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 201 | 找本地录音和采样 | 只读 | 盲测成功 | 第 1–8 轮 |  | `media_search` |
| 202 | 在 Cubase 本地媒体索引里搜索 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 读取机器上已有的索引，可能与刚变更的文件不同。 | `mediabay_cache_search` |
| 203 | 开始试听素材 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `media_preview.start` |
| 204 | 停止试听素材 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `media_preview.stop` |
| 205 | 把声音放到指定音轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_import` |
| 206 | 读片段位置、时长、来源和淡化 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_read` |
| 207 | 挪动音频 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.move` |
| 208 | 剪掉开头 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.trim_left` |
| 209 | 剪掉结尾 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.trim_right` |
| 210 | 改片段响度 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.gain` |
| 211 | 静音一个片段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.mute` |
| 212 | 让声音渐入渐出 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.set_fades` |
| 213 | 复制音频片段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.duplicate` |
| 214 | 把声音切成两段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.split` |
| 215 | 让两段声音平滑衔接 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.crossfade` |
| 216 | 解除两段间的交叉淡化 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.remove_crossfade` |
| 217 | 用这段声音做一件键盘乐器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.create_sampler_track` |
| 218 | 升高半音 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.transpose_up` |
| 219 | 降低半音 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.transpose_down` |
| 220 | 合上片段之间的空隙 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_event_edit.close_gaps` |
| 221 | 指定片段的新时长 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 本轮测了指定秒数，未覆盖所有素材和淡化组合。 | `audio_event_edit.stretch` |
| 222 | 按半音或更小的音分改变音高 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 变调与改时长可一起提交。 | `audio_event_edit.pitch` |
| 223 | 删除指定音频片段 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_events_delete` |

<a id="area-7"></a>

### 7. 混音、音量与接线

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 224 | 看推子、声像和通道状态 | 只读 | 盲测成功 | 第 1–8 轮 |  | `mixer_read` |
| 225 | 播放一段并读取各轨实际电平 | 只读 | 盲测成功 | 第 1–8 轮 | 源轨和编组实测峰值均为 −11.3 dBFS。 | `mixer_meters_read.channels` |
| 226 | 从总输出实时表读取响度 | 只读 | 需界面状态 | — | 实时总输出响度需在 Cubase 界面初始化主响度表；未初始化时返回空值而非静音，整段测量请用 range_loudness。 | `mixer_meters_read.master_loudness` |
| 227 | 测一段声音的整体响度 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 8 秒片段实测 −16.01 LUFS，真峰值 −11.33 dBTP。 | `mixer_meters_read.range_loudness` |
| 228 | 移动音量推子 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.volume_db` |
| 229 | 左右摆放声音 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.pan` |
| 230 | 静音一条轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.mute` |
| 231 | 单独听一条轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.solo` |
| 232 | 解除所有独奏 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 目标轨已复查，未逐条复查所有轨。 | `mixer_edit.unsolo_all` |
| 233 | 解除所有静音 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 目标轨已复查，未逐条复查所有轨。 | `mixer_edit.unmute_all` |
| 234 | 准备录音 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 内部输入能开启。无输入时宿主可保持关闭。 | `mixer_edit.record_enable` |
| 235 | 打开或关闭轨道监听 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 这里只指 Cubase 的轨道输入监听。 | `mixer_edit.monitor` |
| 236 | 开关自动化读取 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.automation_read` |
| 237 | 开关自动化写入 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.automation_write` |
| 238 | 反转信号极性 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.phase_invert` |
| 239 | 调节进入效果器前的音量 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.pre_gain` |
| 240 | 切除低频 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.pre_low_cut` |
| 241 | 切除高频 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.pre_high_cut` |
| 242 | 临时改变混音 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.temporary` |
| 243 | 归还临时改变的设置 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.restore` |
| 244 | 让调制器带动旋钮 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.mod.add` |
| 245 | 改变旋钮自动摆动的幅度 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.mod.set` |
| 246 | 解除调制连接 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_edit.mod.remove` |
| 247 | 看能从哪录音 | 只读 | 盲测成功 | 第 1–8 轮 |  | `routing_read.input` |
| 248 | 看声音可以送到哪 | 只读 | 盲测成功 | 第 1–8 轮 |  | `routing_read.output` |
| 249 | 查看发送目标 | 只读 | 盲测成功 | 第 1–8 轮 |  | `routing_read.send` |
| 250 | 指定输入 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `routing_set.input` |
| 251 | 指定输出或编组 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `routing_set.output` |
| 252 | 连接效果发送 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `routing_set.send` |
| 253 | 开关发送 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_send_edit.enabled` |
| 254 | 调发送音量 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_send_edit.level_db` |
| 255 | 设置发送量是否随推子变化 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_send_edit.pre_fader` |
| 256 | 调整发送的左右位置 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `mixer_send_edit.pan` |
| 257 | 查看可接收音符的乐器 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_routing_read.vst_instrument` |
| 258 | 查看电脑上的外部 MIDI 端口 | 只读 | 盲测成功 | 第 1–8 轮 |  | `midi_routing_read.mme` |
| 259 | 把音符送到指定乐器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `midi_routing_set.vst_instrument` |
| 260 | 断开外部端口并设置音符通道 | 写入/控制 | 补测成功 | 补测 | 输出通道设为 8，未连接外部硬件。 | `midi_routing_set.mme` |

<a id="area-8"></a>

### 8. 乐器、效果器与侧链

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 261 | 找效果器 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugins_search.effect` |
| 262 | 找乐器 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugins_search.instrument` |
| 263 | 找调制器 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugins_search.modulator` |
| 264 | 看插入效果链 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugins_read_slots.inserts` |
| 265 | 看已装的乐器 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugins_read_slots.instruments` |
| 266 | 看哪些调制器正在使用 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugins_read_slots.modulator` |
| 267 | 加载效果器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_load.effect` |
| 268 | 加载乐器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_load.instrument` |
| 269 | 加载调制器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_load.modulator` |
| 270 | 移除效果器 | 写入/控制 | 盲测成功 | 第 4、8 轮 | 移除插入槽效果器并核对槽位变化（与乐器槽移除分别核算）。 | `plugin_remove.effect` |
| 271 | 移除乐器 | 写入/控制 | 盲测成功 | 第 4、8 轮 | 移除乐器槽插件并核对槽位变化（与插入槽移除分别核算）。 | `plugin_remove.instrument` |
| 272 | 移除调制器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_remove.modulator` |
| 273 | 查看插件槽开关 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.inspect_controls` |
| 274 | 暂时跳过一个效果器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.set_bypass` |
| 275 | 查看插件是否在运行 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.inspect_power` |
| 276 | 开关插件电源 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.set_power` |
| 277 | 查看插件当前状态 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.inspect_preset` |
| 278 | 保存当前效果设置 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.save_snapshot` |
| 279 | 套用效果预设 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.apply_preset` |
| 280 | 移动效果位置 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.move` |
| 281 | 移到空槽 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.move_to_empty` |
| 282 | 重排效果器 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.reorder` |
| 283 | 恢复原顺序 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_slot_control.restore_order` |
| 284 | 查询旋钮及其实际单位 | 只读 | 盲测成功 | 第 1–8 轮 |  | `plugin_parameters_read` |
| 285 | 按赫兹或分贝等显示值调节 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_parameters_set.display` |
| 286 | 按从零到一的比例调节 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `plugin_parameters_set.normalized` |
| 287 | 查看侧链输入 | 只读 | 盲测成功 | 第 1–8 轮 |  | `sidechain_read` |
| 288 | 用一轨的声音控制另一轨的效果 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `sidechain_connect` |
| 289 | 查看通道内置处理模块 | 只读 | 盲测成功 | 第 1–8 轮 |  | `channel_strip_read` |
| 290 | 装入处理模块 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `channel_strip_edit.load_empty_module` |
| 291 | 替换模块 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `channel_strip_edit.replace_module` |
| 292 | 调节模块 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `channel_strip_edit.set_parameters` |
| 293 | 清空模块 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `channel_strip_edit.clear_module` |

<a id="area-9"></a>

### 9. 让旋钮跟着歌曲变化

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 294 | 看哪些通道参数可画曲线 | 只读 | 盲测成功 | 第 1–8 轮 |  | `automation_read.channel_keys` |
| 295 | 读取通道曲线 | 只读 | 盲测成功 | 第 1–8 轮 |  | `automation_read.channel_lane` |
| 296 | 读取插件曲线 | 只读 | 盲测成功 | 第 1–8 轮 | 读出 StudioEQ 的三个点，依次为 0、−2.6、0 dB。 | `automation_read.plugin_parameter` |
| 297 | 找到或准备参数曲线 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 测试时曲线已经存在。 | `automation_edit.ensure_lane` |
| 298 | 画音量曲线 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.channel_volume` |
| 299 | 画声像或静音曲线 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.channel_lane` |
| 300 | 画发送量曲线 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.send` |
| 301 | 画插件曲线 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.plugin_parameter` |
| 302 | 微调一个点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.edit_point` |
| 303 | 批改不同的点 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 每个点可以给不同的新值。 | `automation_edit.edit_points` |
| 304 | 只删除指定点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.delete_points` |
| 305 | 改变两点之间的弯曲方式 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.set_curve` |
| 306 | 整体平移或缩放一组点 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `automation_edit.offset_points` |

<a id="area-10"></a>

### 10. 音色制作与采样乐器

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 307 | 按名称找轨道预设并预览内容 | 只读 | 盲测成功 | 第 1–8 轮 | 读到分层与编组信息，未据此认定可以直接整组建轨。 | `track_preset.search` |
| 308 | 单独查询轨道预设细节 | 只读 | 补测成功 | 补测 | 核对已载入轨道预设的结构、插件与输出映射（0.10.1 已修复中文界面 XML 实体兼容）。 | `track_preset.inspect` |
| 309 | 加载轨道预设 | 写入/控制 | 补测成功 | 补测 | 按本地 .trackpreset 文件原生无窗口直载单轨或多轨预设，支持 --background-only 与批处理。 | `track_preset.load` |
| 310 | 查询加载进度 | 写入/控制 | 条件未触发 | — | 仅适用于旧 MediaBay 异步加载任务，原生文件直载无需轮询任务。 | `track_preset.job` |
| 311 | 恢复预设输出连接 | 写入/控制 | 补测成功 | 补测 | 按预设内记录的内部总线关系恢复编组输出，同名双副本各自独立接线不串轨。 | `track_preset.restore_outputs` |
| 312 | 加载音源音色 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `instrument_preset_load.load` |
| 313 | 记住原音色 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `instrument_preset_load.save_snapshot` |
| 314 | 恢复原音色 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `instrument_preset_load.restore_snapshot` |
| 315 | 完成需要等待的加载 | 写入/控制 | 条件未触发 | — | 仅在需要延迟续接的加载流程中触发。 | `instrument_preset_load.finish_load` |
| 316 | 收起音色浏览器 | 写入/控制 | 条件未触发 | — | 仅在开启了自建音色浏览器时触发。 | `instrument_preset_load.close_browser` |
| 317 | 查看采样乐器机架 | 只读 | 盲测成功 | 第 1–8 轮 | 新工程独立读取了机架、两层名称与前 64 项宿主参数。 | `kontakt_rack.inspect` |
| 318 | 查看乐器控制 | 只读 | 盲测成功 | 第 1–8 轮 | 新实例实际读了 80、96 个参数，区分全机架参数和乐器。 | `kontakt_rack.controls` |
| 319 | 加载采样乐器 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 已替换单个乐器并追加另一层。 | `kontakt_rack.load_slot` |
| 320 | 加载音色快照 | 写入/控制 | 补测成功 | 补测 | 在兼容父音色所在槽位直接加载 .nksn 快照并核对插件状态变化。 | `kontakt_rack.load_snapshot` |
| 321 | 载入多乐器文件 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 新轨加载一份包含两件乐器的 Kontakt Multi。 | `kontakt_rack.load_multi` |
| 322 | 连接控制器 | 写入/控制 | 需界面操作 | — | 需在 Kontakt 面板内手动拖拽绑定，工具会返回 ui_required 与操作指引。 | `kontakt_rack.map_control` |
| 323 | 解除控制器映射 | 写入/控制 | 条件未触发 | — | 需先在 Kontakt 内存在已绑定槽位；空槽安全返回 no_change。 | `kontakt_rack.unmap_control` |
| 324 | 分配机架通道 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 两层分别分配到 MIDI 通道 1、2。 | `kontakt_rack.set_routing` |
| 325 | 查单个合成器用法 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.guide` |
| 326 | 重新载入并核对音色设置 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.reload_check` |
| 327 | 在合成器内部接线并保存 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 使用本机可用的 NEXUS 资源。 | `synth_patch.wire` |
| 328 | 查合成器可编辑范围 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.capabilities` |
| 329 | 从初始音色开始制作 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.init` |
| 330 | 查看音色结构与依赖 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.inspect` |
| 331 | 查合成器具体参数 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.params` |
| 332 | 预演音色修改 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.plan` |
| 333 | 局部修改并另存音色 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.edit` |
| 334 | 应用到乐器轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.apply` |
| 335 | 恢复原来音色 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.restore` |
| 336 | 创建音色备份 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.snapshot` |
| 337 | 比较两版音色 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.compare` |
| 338 | 导出音色 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.export` |
| 339 | 搜索波表或音色 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.search` |
| 340 | 预览声音素材 | 只读 | 盲测成功 | 第 1–8 轮 |  | `synth_patch.preview` |
| 341 | 让不同琴键播放不同采样 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 把采样分配到两个键区。 | `synth_patch.map` |
| 342 | 浏览预设库里的音色标签 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 验证了查询已有标签，未验证创建音色库。 | `synth_patch.bank` |
| 343 | 查找琶音图样文件 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 验证了查找，未验证编辑图样。 | `synth_patch.arp` |
| 344 | 用同一段音符比较声音 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 使用独立插件试听，不经过工程通道的混音效果。 | `synth_patch.audition` |
| 345 | 打开副本编辑器 | 写入/控制 | 补测成功 | 补测 | 打开隔离合成器副本编辑器（PatchDesk），不直接改动 Cubase 轨道状态。 | `synth_patch.editor` |
| 346 | 收回编辑器结果 | 写入/控制 | 需界面操作 | — | 回收协议已实测可用，实际参数变更取回依赖人工在副本窗口内的交互调节。 | `synth_patch.editor_result` |

<a id="area-11"></a>

### 11. 导出、试听与核对文件

| 编号 | 我想做什么 | 属性 | 实测结果 | 轮次 | 说明 | 查找线索 |
|---:|---|---|---|---|---|---|
| 347 | 将混音导出为声音文件 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_export_render.mixdown_start` |
| 348 | 直接勾选通道导出分轨 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 以指定通道列表实导双声道文件，不依赖切静音。 | `audio_export_render.stems` |
| 349 | 从另一条连接查看导出进度 | 只读 | 盲测成功 | 第 1–8 轮 | 第二条连接看到了正在导出的同一任务。 | `audio_export_render.mixdown_status` |
| 350 | 继续查询未结束的导出 | 只读 | 盲测成功 | 第 1–8 轮 |  | `audio_export_render.mixdown_poll` |
| 351 | 向导出任务请求取消 | 写入/控制 | 条件未触发 | — | 支持在多通道队列中停止后续尚未开始的分轨（见新增能力表）；不支持中途打断正在同步渲染的单份文件。 | `audio_export_render.mixdown_cancel` |
| 352 | 就地渲染成音频 | 写入/控制 | 盲测成功 | 第 1–8 轮 |  | `audio_export_render.render_in_place` |
| 353 | 撤销刚才的就地渲染 | 写入/控制 | 盲测成功 | 第 1–8 轮 | 撤回生成轨，恢复原片段的声音，音频文件保留。后续有新编辑时旧回执不会越过它。 | `audio_export_render.render_in_place_undo` |
| 354 | 记录导出前文件状态 | 只读 | 盲测成功 | 第 1–8 轮 |  | `wav_export_verify.baseline` |
| 355 | 核验导出结果 | 只读 | 盲测成功 | 第 1–8 轮 | 独立检查导出的帧数和文件摘要。 | `wav_export_verify.verify` |
| 356 | 检查声音文件格式和电平 | 只读 | 盲测成功 | 第 1–8 轮 |  | `wav_export_verify.inspect` |
