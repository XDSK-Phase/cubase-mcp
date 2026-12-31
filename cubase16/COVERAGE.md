# Cubase 16 MCP 0.10 可以做什么？

[中文安装](QUICKSTART.zh-CN.md) · [English quick start](QUICKSTART.md) · [返回版本目录](README.md)

**盲测完成 327 / 356（91.9%）**。维护者另外做成 2 项，合计 329 项。另有 4 项证据不足、23 项这轮没测。

**Windows x64 · Cubase Pro 16.0.5.174.** Across seven rounds, fresh GPT‑6.3 Astra sessions completed 327 of 356 operation cases. Maintainer checks added 2. Another 4 had insufficient evidence and 23 were untested. This is cumulative coverage across the development cycle, not a first-try success rate or a full rerun of the final build.

## 读表方法

一个工具能干好几件事。比如同一个编辑工具能分割、复制或拉伸声音，这三件事分别算。重复调用、换个名字、给十条轨道做同一件事都只算一次。编号对应本轮事先列出的标准工具功能，不涵盖 Cubase 的全部菜单、每种参数组合或每款插件。

- **盲测完成**　新会话只看面向使用者的资料和测试条件，自己决定用哪个工具、填什么参数。维护者审核后按原请求投递，把真实回执交还给测试者。对照请求和返回内容归属，重复成功只计一次。
- **补测完成**　只有维护者补测做成，未记入盲测成绩。
- **尚未证实**　试过，但没有足够证据确认目标。比如只收到框选时间的命令回执。
- **本轮未测**　还没在这轮实际执行，不能由此判断支持与否。

测试使用自建工程和隔离素材。工程操作走真实 Cubase，文件转换和独立音色试听走相应的本地处理流程。完成要求与任务相符的实际结果。仅列出接口、收到排队提示或拿到停播旧电平均不算。也不以音色偏好、物理声卡性能或录音品质作为这张表的结论。

“轮次”列是有证据的轮次。尚未证实的条目列出尝试轮次。表中英文是检索线索，点号后面的字用于区分操作，不能直接当作调用语法。标准 full 配置包含 83 个入口。专属实时监听扩展另行启用，默认关闭，未计入这张表。

## 按用途查

| 用途 | 总项 | 盲测完成 | 补测完成 | 尚未证实 | 本轮未测 |
|---|---:|---:|---:|---:|---:|
| [工程、播放与选区](#area-1) | 55 | 50 | 1 | 2 | 2 |
| [节拍与歌曲结构](#area-2) | 32 | 30 | 0 | 1 | 1 |
| [轨道、文件夹与乐器叠层](#area-3) | 34 | 34 | 0 | 0 | 0 |
| [乐句与共享副本](#area-4) | 16 | 16 | 0 | 0 | 0 |
| [写音符与控制演奏](#area-5) | 63 | 60 | 0 | 0 | 3 |
| [录音、采样与剪辑](#area-6) | 23 | 23 | 0 | 0 | 0 |
| [混音、音量与接线](#area-7) | 37 | 35 | 1 | 1 | 0 |
| [乐器、效果器与侧链](#area-8) | 33 | 33 | 0 | 0 | 0 |
| [让旋钮跟着歌曲变化](#area-9) | 13 | 13 | 0 | 0 | 0 |
| [音色制作与采样乐器](#area-10) | 40 | 24 | 0 | 0 | 16 |
| [导出、试听与核对文件](#area-11) | 10 | 9 | 0 | 0 | 1 |
| **合计** | 356 | 327 | 2 | 4 | 23 |

## 七轮实测与使用者反馈

每轮尽量换题。22 份独立的 AI 使用体验评分按百分制展示，只供参考。分数不参与计数，范围不同也不适合直接比高低。前轮做成、后轮修复的操作都保留在证据记录中。

| 轮次 | 当轮完成 | 首次做成 | 累计 | 体验分 | 重点 |
|---|---:|---:|---:|---|---|
| 1 | 33 | 33 | 33 | 双轨问答 93 · 常规混音 87 | 两轨写音符、混音与组合调用。区分写入结果和后续步骤。 |
| 2 | 106 | 94 | 127 | 时间线 93 · 乐句编辑 72 · 工程组织 93 · 播放与节拍 89 | 时间线、轨道堆栈、复制与变速。记下了复制内容丢失和选区问题。 |
| 3 | 72 | 60 | 187 | 音符和文件 95 · 歌词与奏法 90 · 音频剪辑 94 | 复查复制的音符和控制点，核对歌词、奏法、音频时长与音高。 |
| 4 | 81 | 67 | 254 | 混音台 89 · 效果链 95 · 调制和路由 96 | 混音、插入效果、侧链与调制。把输入开关明确没生效与未知结果分开处理。 |
| 5 | 49 | 36 | 290 | 合成器 87 · 导出 76 · 素材与选区 90 | 就地渲染的专用撤销凭据失效。修复后第六轮复测通过。 |
| 6 | 62 | 31 | 321 | 工程管理 84 · 导出与撤销 90 · 内录与自动化 91 · 采样与音色 94 · 共享与撤销 78 | 从冷启动到另存和切换工程，验证内录与两套撤销。发现范围工具会妨碍乐句操作。 |
| 7 | 21 | 6 | 327 | 共享变奏 93 · 电平与响度 93 | 修复选区工具切换，确认共享与独立变化。播放测量后补齐通道名，后续读数可直接定位轨道。 |

## 使用时值得留意

- MIDI 乐句共享时改一边会影响所有共享副本。第七轮实测共享后追加一音，两块同步。解除共享再改音高，只有副本改变。
- 用范围工具后再改对象，涉及片段选择的命令可切回对象选择工具，并保持箭头工具。普通读取和混音无需这个切换。
- 工程内对已有映射的奏法修改和映射文件编辑都测试过。给另一条轨分配映射、多轨预设按文件直接创建和保存整组，均不作为本版已完成能力。
- 同名轨道可用精确 ID。渲染的专用撤销遇到后来的编辑会保留当前历史，不越过这一步。
- 独立合成器处理需要可用的插件和依赖，商业插件、音色库和用户工程不随源码分发。

## 每项操作

<a id="area-1"></a>

### 1. 工程、播放与选区

工程就是一首歌的工作文件。播放头是正在播放的位置，左右定位点决定循环播放哪一段。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 1 | 检查连到哪一版 Cubase | 盲测完成 | 4、6 |  | `cubase_status` |
| 2 | 启动 Cubase 并连接 | 盲测完成 | 6 | 从未运行状态连到指定版本。 | `cubase_launch` |
| 3 | 建一份新工程 | 盲测完成 | 6 |  | `project_create.create` |
| 4 | 列出可用模板 | 盲测完成 | 6 |  | `project_create.templates` |
| 5 | 打开指定工程 | 盲测完成 | 6 |  | `project_switch.open` |
| 6 | 改用已打开的另一份工程 | 盲测完成 | 6 |  | `project_switch.switch` |
| 7 | 保存工程 | 盲测完成 | 6 |  | `project_save.save` |
| 8 | 另存一份副本 | 盲测完成 | 2、6 | 只给名称时会使用配置的工程输出目录。 | `project_save.save_copy` |
| 9 | 单独保留一份自动备份 | 尚未证实 | 6 | 这次未指定允许备份的工程文件。 | `project_save.preserve_auto_save` |
| 10 | 关掉当前工程 | 盲测完成 | 6 | 只操作本轮自建副本。 | `project_close.close` |
| 11 | 让 Cubase 正常退出 | 补测完成 | 2 | 由维护者在测试工程收尾时确认。 | `project_close.quit` |
| 12 | 一眼看清轨道和片段 | 盲测完成 | 1、2、5、6、7 | 路径表示已有文件。是否有修改另看 modified。 | `project_overview` |
| 13 | 查片段和素材的起止位置 | 盲测完成 | 3、5、6、7 |  | `arrangement_read` |
| 14 | 查工程和混音台的撤销记录 | 盲测完成 | 6 |  | `project_history.read` |
| 15 | 对比两次观察并报告变化 | 盲测完成 | 2 |  | `project_history.watch` |
| 16 | 把窗口缩放到某段 | 盲测完成 | 2 |  | `project_view_range.range` |
| 17 | 让时间线缩放到整首歌 | 盲测完成 | 6 | 实测缩放有变化。屏幕左边界未逐像素核实。 | `project_view_range.full` |
| 18 | 看播放头在哪、是否在播放 | 盲测完成 | 2、5、6、7 |  | `transport_read` |
| 19 | 播放 | 盲测完成 | 2 |  | `transport_control.play` |
| 20 | 暂停或停止 | 盲测完成 | 2、6 |  | `transport_control.stop` |
| 21 | 启动录音 | 盲测完成 | 6 | 用内部编组测试启停。未确认形成可用录音，也没接麦克风。 | `transport_control.record` |
| 22 | 回到开头 | 盲测完成 | 2 |  | `transport_control.return_to_zero` |
| 23 | 前进一小节 | 盲测完成 | 2 |  | `transport_control.step_bar_forward` |
| 24 | 后退一小节 | 盲测完成 | 2 |  | `transport_control.step_bar_back` |
| 25 | 到末尾 | 盲测完成 | 2 |  | `transport_control.goto_end` |
| 26 | 跳到左定位点 | 盲测完成 | 2 |  | `transport_control.to_left_locator` |
| 27 | 跳到右定位点 | 盲测完成 | 2 |  | `transport_control.to_right_locator` |
| 28 | 跳到下一个标记 | 盲测完成 | 2 |  | `transport_control.locate_next_marker` |
| 29 | 跳到上一个标记 | 盲测完成 | 2 |  | `transport_control.locate_prev_marker` |
| 30 | 按编号跳转 | 盲测完成 | 2 |  | `transport_control.locate_marker` |
| 31 | 切换循环 | 盲测完成 | 2 |  | `transport_control.toggle_cycle` |
| 32 | 开关节拍器 | 盲测完成 | 2 |  | `transport_control.toggle_metronome` |
| 33 | 定位到小节或秒 | 盲测完成 | 2 |  | `transport_control.set_position` |
| 34 | 设置循环左右边界 | 盲测完成 | 2 |  | `transport_control.set_locators` |
| 35 | 选中轨道 | 盲测完成 | 2 |  | `project_select.tracks` |
| 36 | 在原选择上加选 | 盲测完成 | 2 |  | `project_select.add` |
| 37 | 选中音符片段 | 盲测完成 | 7 | 实机读回的两段正是指定的两段。 | `project_select.parts` |
| 38 | 选中音频片段 | 盲测完成 | 3 |  | `project_select.audio_events` |
| 39 | 选中装有多个声音片段的组合 | 本轮未测 | — | 普通声音片段的选择不计入这里。 | `project_select.audio_parts` |
| 40 | 单独框选一段时间 | 尚未证实 | 5、7 | 确认命令已送达，没能独立读回框选的两端。 | `project_select.time_range` |
| 41 | 插入空白，把后面的声音向后推 | 盲测完成 | 5 | 在 88 秒处插入 2 秒，尾端从 96 秒移到 98 秒。 | `project_select.insert_silence` |
| 42 | 在选区两头切开 | 盲测完成 | 5 | 原来 60–70 秒的一段变成三段，切口在 62 秒和 66 秒。 | `project_select.split_range` |
| 43 | 按选区裁剪 | 盲测完成 | 5 | 原段 74–84 秒，裁后 76–80 秒。 | `project_select.crop_range` |
| 44 | 查看还在等待处理的编辑回执 | 盲测完成 | 5 | 只列支持的待处理回执，本次列表为空。 | `cubase_command.list` |
| 45 | 处理一条待确认的编辑回执 | 本轮未测 | — | 没有合适的待处理回执。 | `cubase_command.run` |
| 46 | 一次完成多步操作 | 盲测完成 | 1、2、3、4、5、6、7 |  | `cubase_batch.run` |
| 47 | 让后一步直接用上一步的结果 | 盲测完成 | 1、2、3、4、5、6、7 |  | `cubase_batch.reuse` |
| 48 | 把几次改动合成一步撤销 | 盲测完成 | 1、2、3、4、5、6、7 | 看具体批次的撤销记录。部分操作会各占一步。 | `cubase_batch.fold` |
| 49 | 撤销工程操作 | 盲测完成 | 6 |  | `undo_edit.project_undo` |
| 50 | 重做工程操作 | 盲测完成 | 6 |  | `undo_edit.project_redo` |
| 51 | 撤销推子操作 | 盲测完成 | 6 | 推子从 −7.5 dB 回到 0 dB。 | `undo_edit.mixer_undo` |
| 52 | 重做推子操作 | 盲测完成 | 6 | 重做后回到 −7.5 dB。 | `undo_edit.mixer_redo` |
| 53 | 按指定回执撤销一批修改 | 盲测完成 | 6 | 四个音和一条控制记录一起提交。 | `undo_edit.midi_batch` |
| 54 | 撤销建轨 | 盲测完成 | 6 |  | `undo_edit.track_creation` |
| 55 | 撤销删轨 | 盲测完成 | 6 |  | `undo_edit.track_removal` |

<a id="area-2"></a>

### 2. 节拍与歌曲结构

速度是每分钟走多少拍，拍号决定一小节有几拍。播放链可以让副歌多播一遍，原片段留在原处。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 56 | 改速度 | 盲测完成 | 6 |  | `tempo_edit.set_tempo` |
| 57 | 设置固定速度 | 尚未证实 | 2、6 | 测试工程启用了速度轨，未验证切到固定模式后写入。 | `tempo_edit.set_fixed_tempo` |
| 58 | 加变速点 | 盲测完成 | 2 |  | `tempo_edit.add_node` |
| 59 | 改变速点 | 盲测完成 | 2 |  | `tempo_edit.edit_node` |
| 60 | 删变速点 | 盲测完成 | 2 |  | `tempo_edit.delete_node` |
| 61 | 添加拍号变化 | 盲测完成 | 2 |  | `time_signature_edit.add` |
| 62 | 改拍号 | 盲测完成 | 2 |  | `time_signature_edit.edit` |
| 63 | 去掉一次变拍 | 盲测完成 | 2 |  | `time_signature_edit.delete` |
| 64 | 读和弦进行 | 盲测完成 | 2 |  | `chords_edit.read` |
| 65 | 添加和弦 | 盲测完成 | 2 |  | `chords_edit.add` |
| 66 | 移除和弦 | 盲测完成 | 2 |  | `chords_edit.remove` |
| 67 | 替换和弦 | 盲测完成 | 2 |  | `chords_edit.replace` |
| 68 | 查哪些轨道跟着和弦走 | 盲测完成 | 2 |  | `chords_edit.read_followers` |
| 69 | 设置跟随和弦的声部 | 盲测完成 | 2 |  | `chords_edit.set_follow` |
| 70 | 查单点标记 | 盲测完成 | 2 |  | `markers_edit.position.read` |
| 71 | 打一个定位标记 | 盲测完成 | 2 |  | `markers_edit.position.create` |
| 72 | 改定位标记 | 盲测完成 | 2 |  | `markers_edit.position.edit` |
| 73 | 删定位标记 | 盲测完成 | 2 |  | `markers_edit.position.delete` |
| 74 | 查循环标记 | 盲测完成 | 2 |  | `markers_edit.cycle.read` |
| 75 | 标出一段循环 | 盲测完成 | 2 |  | `markers_edit.cycle.create` |
| 76 | 调整循环段 | 盲测完成 | 2 |  | `markers_edit.cycle.edit` |
| 77 | 删循环标记 | 盲测完成 | 2 |  | `markers_edit.cycle.delete` |
| 78 | 看各段范围 | 盲测完成 | 2 |  | `markers_edit.arranger.read` |
| 79 | 划分主歌和副歌 | 盲测完成 | 2 |  | `markers_edit.arranger.create` |
| 80 | 改段名或边界 | 盲测完成 | 2 |  | `markers_edit.arranger.edit` |
| 81 | 删掉源段 | 盲测完成 | 2 |  | `markers_edit.arranger.delete` |
| 82 | 查看各段播放顺序 | 盲测完成 | 2 |  | `markers_edit.arranger_chain.read` |
| 83 | 把段落加到播放列表 | 盲测完成 | 2 |  | `markers_edit.arranger_chain.append` |
| 84 | 复制播放条目并保留次数 | 盲测完成 | 2 |  | `markers_edit.arranger_chain.copy` |
| 85 | 改变一段的循环播放次数 | 本轮未测 | — | 复制条目保留次数，不能证明能单独改次数。 | `markers_edit.arranger_chain.repeats` |
| 86 | 只换播放顺序 | 盲测完成 | 2 |  | `markers_edit.arranger_chain.move` |
| 87 | 只移除某一次播放 | 盲测完成 | 2 | 移除播放列表中的引用，保留原来的段落。 | `markers_edit.arranger_chain.delete` |

<a id="area-3"></a>

### 3. 轨道、文件夹与乐器叠层

一条轨道可以放一件乐器。文件夹帮你收纳轨道，编组能让几条轨道共用一个音量推子。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 88 | 建音符轨 | 盲测完成 | 1、2、3、4、6、7 |  | `tracks_create.midi` |
| 89 | 建音频轨 | 盲测完成 | 1、2、3、4、5、6 |  | `tracks_create.audio` |
| 90 | 建乐器轨 | 盲测完成 | 2、4 |  | `tracks_create.instrument` |
| 91 | 建文件夹 | 盲测完成 | 2 |  | `tracks_create.folder` |
| 92 | 建编组总线 | 盲测完成 | 1、2、6 |  | `tracks_create.group` |
| 93 | 建效果返回轨 | 盲测完成 | 2、4、6 |  | `tracks_create.fx` |
| 94 | 建标记轨 | 盲测完成 | 2 |  | `tracks_create.marker` |
| 95 | 建采样器轨 | 盲测完成 | 2 |  | `tracks_create.sampler` |
| 96 | 建鼓轨 | 盲测完成 | 2 |  | `tracks_create.drum` |
| 97 | 建编曲轨 | 盲测完成 | 2 |  | `tracks_create.arranger` |
| 98 | 建和弦轨 | 盲测完成 | 2 |  | `tracks_create.chord` |
| 99 | 改轨道名 | 盲测完成 | 2 |  | `track_rename` |
| 100 | 删除指定轨道 | 盲测完成 | 2 |  | `tracks_delete` |
| 101 | 把几条轨道打包进新文件夹 | 盲测完成 | 2 |  | `tracks_group_to_folder` |
| 102 | 看单声道或立体声 | 盲测完成 | 2 |  | `track_organize.read_channel_configuration` |
| 103 | 切换单声道和立体声 | 盲测完成 | 2 |  | `track_organize.set_channel_configuration` |
| 104 | 看工程调色板 | 盲测完成 | 2 |  | `track_organize.read_palette` |
| 105 | 看轨道当前颜色 | 盲测完成 | 2 |  | `track_organize.read_color` |
| 106 | 给轨道上色 | 盲测完成 | 2 |  | `track_organize.set_color` |
| 107 | 移入或移出文件夹 | 盲测完成 | 2 |  | `track_organize.move_to_folder` |
| 108 | 改变轨道顺序 | 盲测完成 | 2 |  | `track_organize.reorder` |
| 109 | 展开文件夹 | 盲测完成 | 2 |  | `track_organize.expand_folder` |
| 110 | 收起文件夹 | 盲测完成 | 2 |  | `track_organize.collapse_folder` |
| 111 | 显示用过的自动化 | 盲测完成 | 2 |  | `track_organize.show_used_automation` |
| 112 | 展开轨道的自动化 | 盲测完成 | 2 |  | `track_organize.expand_automation` |
| 113 | 收起自动化 | 盲测完成 | 2 |  | `track_organize.collapse_automation` |
| 114 | 列出轨道版本 | 盲测完成 | 2 |  | `track_organize.read_versions` |
| 115 | 建空白轨道版本 | 盲测完成 | 2 |  | `track_organize.new_version` |
| 116 | 复制当前版本 | 盲测完成 | 2 |  | `track_organize.duplicate_version` |
| 117 | 回上一个版本 | 盲测完成 | 2 |  | `track_organize.previous_version` |
| 118 | 到下一个版本 | 盲测完成 | 2 |  | `track_organize.next_version` |
| 119 | 整轨复制 | 盲测完成 | 2 |  | `track_organize.duplicate_tracks` |
| 120 | 把多件乐器叠在一起演奏 | 盲测完成 | 2 |  | `track_organize.move_to_new_stack` |
| 121 | 设置各层的琴键范围、力度或移调 | 盲测完成 | 2 | 确认设置已存入。各层的发声效果仍要按乐器分别判断。 | `track_organize.set_layer_filters` |

<a id="area-4"></a>

### 4. 乐句与共享副本

乐句是一盒音符。普通副本各改各的，共享副本一起变。解除共享后就能单独改第二遍的尾音。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 122 | 新建一段空白乐句 | 盲测完成 | 1、2、3、6、7 |  | `part_create` |
| 123 | 独立复制乐句和控制点 | 盲测完成 | 1 |  | `part_duplicate` |
| 124 | 移动整段 | 盲测完成 | 2 |  | `part_edit.move` |
| 125 | 改左边界 | 盲测完成 | 2 |  | `part_edit.resize_left` |
| 126 | 调整乐句右边界和内容 | 盲测完成 | 2 |  | `part_edit.resize_right` |
| 127 | 普通裁剪右边界 | 盲测完成 | 2 |  | `part_edit.resize_right_normal` |
| 128 | 保留外框、挪动里面的音符 | 盲测完成 | 2 |  | `part_edit.slip` |
| 129 | 从左端拉伸 | 盲测完成 | 2 |  | `part_edit.stretch_left` |
| 130 | 从右端拉伸 | 盲测完成 | 2 |  | `part_edit.stretch_right` |
| 131 | 一分为二 | 盲测完成 | 2 |  | `part_edit.split` |
| 132 | 复制成会同步变化的乐句 | 盲测完成 | 7 | 给原句补一个音，两边都变成六个音。 | `part_edit.duplicate_shared` |
| 133 | 解除共享、独立修改 | 盲测完成 | 7 | 解除后只改副本，原句尾音仍是 71，副本是 67。 | `part_edit.to_real_copy` |
| 134 | 一批乐句一起挪 | 盲测完成 | 2 |  | `parts_batch_move.move` |
| 135 | 一批乐句只移动内容 | 盲测完成 | 2 |  | `parts_batch_move.slip` |
| 136 | 把几段乐句粘起来 | 盲测完成 | 7 | 两个各三音的片段变成一个六音乐句。 | `parts_glue` |
| 137 | 删除指定乐句 | 盲测完成 | 2 |  | `parts_delete` |

<a id="area-5"></a>

### 5. 写音符与控制演奏

MIDI 记录按哪颗键、什么时候按、用多大力。CC 是连续控制信息，可以表示踏板或表情。奏法让同一个音拉长、跳奏或用别的方式演奏。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 138 | 看音符、位置和力度 | 盲测完成 | 1、2、3、6、7 |  | `midi_read_notes.read` |
| 139 | 查看歌词和乐谱上的演奏标记 | 盲测完成 | 3 |  | `midi_read_notes.score` |
| 140 | 看哪些乐句共用音符 | 盲测完成 | 7 | 同时读到了共享的两个乐句。 | `midi_read_notes.shared` |
| 141 | 按指定节奏或和弦写入乐句 | 盲测完成 | 2 |  | `midi_compose.generate` |
| 142 | 只预演不写入 | 盲测完成 | 5 |  | `midi_compose.preview` |
| 143 | 写入多颗音符 | 盲测完成 | 1、2、3、6、7 |  | `midi_add_notes.add` |
| 144 | 指定新音符的松键力度 | 盲测完成 | 1、3 | 这里测的是新音。已有音单独改松键力度还有例外。 | `midi_add_notes.release` |
| 145 | 改音高、时间或力度 | 盲测完成 | 1、7 |  | `midi_edit_notes.edit` |
| 146 | 直接替换某颗音的歌词 | 盲测完成 | 3 |  | `midi_edit_notes.lyrics` |
| 147 | 让音符靠近节拍线 | 盲测完成 | 1 |  | `midi_transform_notes.quantize` |
| 148 | 整体移调 | 盲测完成 | 1 |  | `midi_transform_notes.transpose` |
| 149 | 成比例改力度 | 盲测完成 | 1 |  | `midi_transform_notes.velocity_scale` |
| 150 | 渐强或渐弱 | 盲测完成 | 3 |  | `midi_transform_notes.velocity_ramp` |
| 151 | 给时间力度加微小变化 | 盲测完成 | 1 |  | `midi_transform_notes.humanize` |
| 152 | 让相邻音连起来 | 盲测完成 | 3 |  | `midi_transform_notes.legato` |
| 153 | 改成同一音长 | 盲测完成 | 3 |  | `midi_transform_notes.fixed_length` |
| 154 | 成比例伸缩音长 | 盲测完成 | 1 |  | `midi_transform_notes.scale_length` |
| 155 | 把同时按下的音错开 | 盲测完成 | 1 | 将和弦里的音依次错开。原生扫弦开关另列。 | `midi_transform_notes.strum` |
| 156 | 添加可调的原生扫弦 | 本轮未测 | — | 普通错开音符的测试单列。 | `midi_transform_notes.native_strum_apply` |
| 157 | 重置原生扫弦 | 本轮未测 | — | 需单独核对原生扫弦状态。 | `midi_transform_notes.native_strum_reset` |
| 158 | 删除指定音符或控制点 | 盲测完成 | 3 |  | `midi_delete_events` |
| 159 | 改音符或事件的发送通道 | 盲测完成 | 2 |  | `midi_set_event_channels` |
| 160 | 读踏板和表情等控制点 | 盲测完成 | 1、3 |  | `midi_read_controls` |
| 161 | 画控制器点 | 盲测完成 | 3 |  | `midi_add_controls.add` |
| 162 | 一次画渐变线 | 盲测完成 | 3 |  | `midi_add_controls.ramp` |
| 163 | 单独改指定控制点 | 盲测完成 | 1、3 |  | `midi_edit_controls.edit` |
| 164 | 整段调整控制值 | 盲测完成 | 1 |  | `midi_edit_controls.scale` |
| 165 | 减少密集的控制点 | 盲测完成 | 3 |  | `midi_edit_controls.thin` |
| 166 | 读取弯音 | 盲测完成 | 3 |  | `midi_read_lanes.pitch_bend` |
| 167 | 读取音色切换 | 盲测完成 | 3 |  | `midi_read_lanes.program_change` |
| 168 | 读取整通道按压 | 盲测完成 | 3 |  | `midi_read_lanes.channel_pressure` |
| 169 | 读取单音按压 | 盲测完成 | 3 |  | `midi_read_lanes.poly_pressure` |
| 170 | 读取设备专用消息 | 盲测完成 | 3 |  | `midi_read_lanes.sysex` |
| 171 | 写入弯音 | 盲测完成 | 3 |  | `midi_add_lane_points.pitch_bend` |
| 172 | 写入音色切换 | 盲测完成 | 3 |  | `midi_add_lane_points.program_change` |
| 173 | 写入整通道按压 | 盲测完成 | 3 |  | `midi_add_lane_points.channel_pressure` |
| 174 | 写入单音按压 | 盲测完成 | 3 |  | `midi_add_lane_points.poly_pressure` |
| 175 | 按事件更改弯音或压力等控制 | 盲测完成 | 3 |  | `midi_edit_lane_points.edit` |
| 176 | 改设备专用消息 | 盲测完成 | 3 |  | `midi_edit_lane_points.sysex` |
| 177 | 读单个音符的表情曲线 | 盲测完成 | 3 |  | `note_expression_read` |
| 178 | 给音符建表情曲线 | 盲测完成 | 3 |  | `note_expression_edit.initialize` |
| 179 | 增加一条表情参数 | 盲测完成 | 3 |  | `note_expression_edit.add_parameter` |
| 180 | 添加表情点 | 盲测完成 | 3 |  | `note_expression_edit.add_points` |
| 181 | 修改表情点 | 盲测完成 | 3 |  | `note_expression_edit.edit_points` |
| 182 | 删除表情点 | 盲测完成 | 3 |  | `note_expression_edit.delete_points` |
| 183 | 读奏法映射文件 | 盲测完成 | 5 |  | `expression_map.read` |
| 184 | 预览补偿变化 | 盲测完成 | 5 |  | `expression_map.preview` |
| 185 | 修改映射文件 | 盲测完成 | 5 | 改完另存映射文件，再读回核对。 | `expression_map.edit` |
| 186 | 查询映射设置窗口 | 盲测完成 | 5 |  | `expression_map.setup_state` |
| 187 | 打开映射设置 | 本轮未测 | — | 查询窗口状态并未打开它。 | `expression_map.open_setup` |
| 188 | 查轨道正在用的映射 | 盲测完成 | 3 | 只读当前指派。更换轨道映射另行处理。 | `expression_map.read_track` |
| 189 | 查工程含有哪些映射 | 盲测完成 | 3、5 |  | `expression_map.read_project` |
| 190 | 给一颗音加演奏记号 | 盲测完成 | 3 |  | `expression_map.note_add` |
| 191 | 移除一颗音的演奏记号 | 盲测完成 | 3 |  | `expression_map.note_remove` |
| 192 | 加入持续奏法 | 盲测完成 | 3 | 可在某个位置切换奏法并保持。 | `expression_map.dir_add` |
| 193 | 移动奏法切换位置 | 盲测完成 | 3 |  | `expression_map.dir_move` |
| 194 | 去掉持续奏法 | 盲测完成 | 3 |  | `expression_map.dir_remove` |
| 195 | 导出一个乐句 | 盲测完成 | 3 |  | `midi_file_io.export_part` |
| 196 | 导出多轨音符文件 | 盲测完成 | 3 | 同一个 MIDI 文件里保留多条轨。 | `midi_file_io.export_tracks` |
| 197 | 导入到乐句 | 盲测完成 | 3 |  | `midi_file_io.import_into_part` |
| 198 | 分析标准音符文件 | 盲测完成 | 3 |  | `smf_file_exchange.inspect` |
| 199 | 按轨拆开音符文件 | 盲测完成 | 3 |  | `smf_file_exchange.split` |
| 200 | 把多轨合成一个音符文件 | 盲测完成 | 3 |  | `smf_file_exchange.bundle` |

<a id="area-6"></a>

### 6. 录音、采样与剪辑

音频片段是时间线上的一段声音。裁剪决定从哪儿开始听，拉伸改变播放时长，淡化让开头或结尾更自然。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 201 | 找本地录音和采样 | 盲测完成 | 3、5 |  | `media_search` |
| 202 | 在 Cubase 本地媒体索引里搜索 | 盲测完成 | 6 | 读取机器上已有的索引，可能与刚变更的文件不同。 | `mediabay_cache_search` |
| 203 | 开始试听素材 | 盲测完成 | 5 |  | `media_preview.start` |
| 204 | 停止试听素材 | 盲测完成 | 5 |  | `media_preview.stop` |
| 205 | 把声音放到指定音轨 | 盲测完成 | 1、3、5、6 |  | `audio_import` |
| 206 | 读片段位置、时长、来源和淡化 | 盲测完成 | 3、5 |  | `audio_event_read` |
| 207 | 挪动音频 | 盲测完成 | 3 |  | `audio_event_edit.move` |
| 208 | 剪掉开头 | 盲测完成 | 3 |  | `audio_event_edit.trim_left` |
| 209 | 剪掉结尾 | 盲测完成 | 3、5、6 |  | `audio_event_edit.trim_right` |
| 210 | 改片段响度 | 盲测完成 | 3 |  | `audio_event_edit.gain` |
| 211 | 静音一个片段 | 盲测完成 | 3 |  | `audio_event_edit.mute` |
| 212 | 让声音渐入渐出 | 盲测完成 | 3 |  | `audio_event_edit.set_fades` |
| 213 | 复制音频片段 | 盲测完成 | 3、5 |  | `audio_event_edit.duplicate` |
| 214 | 把声音切成两段 | 盲测完成 | 3 |  | `audio_event_edit.split` |
| 215 | 让两段声音平滑衔接 | 盲测完成 | 3 |  | `audio_event_edit.crossfade` |
| 216 | 解除两段间的交叉淡化 | 盲测完成 | 3 |  | `audio_event_edit.remove_crossfade` |
| 217 | 用这段声音做一件键盘乐器 | 盲测完成 | 3 |  | `audio_event_edit.create_sampler_track` |
| 218 | 升高半音 | 盲测完成 | 3 |  | `audio_event_edit.transpose_up` |
| 219 | 降低半音 | 盲测完成 | 3 |  | `audio_event_edit.transpose_down` |
| 220 | 合上片段之间的空隙 | 盲测完成 | 3 |  | `audio_event_edit.close_gaps` |
| 221 | 指定片段的新时长 | 盲测完成 | 3 | 本轮测了指定秒数，未覆盖所有素材和淡化组合。 | `audio_event_edit.stretch` |
| 222 | 按半音或更小的音分改变音高 | 盲测完成 | 3 | 变调与改时长可一起提交。 | `audio_event_edit.pitch` |
| 223 | 删除指定音频片段 | 盲测完成 | 3 |  | `audio_events_delete` |

<a id="area-7"></a>

### 7. 混音、音量与接线

声像控制声音偏左还是偏右。发送可以复制一部分声音去加混响。监听让你听到某条轨的输入。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 224 | 看推子、声像和通道状态 | 盲测完成 | 4、6、7 |  | `mixer_read` |
| 225 | 播放一段并读取各轨实际电平 | 盲测完成 | 7 | 源轨和编组实测峰值均为 −11.3 dBFS。 | `mixer_meters_read.channels` |
| 226 | 从总输出实时表读取响度 | 尚未证实 | 5、7 | 本机实时总表没有初始化。区间响度另列。 | `mixer_meters_read.master_loudness` |
| 227 | 测一段声音的整体响度 | 盲测完成 | 5、7 | 8 秒片段实测 −16.01 LUFS，真峰值 −11.33 dBTP。 | `mixer_meters_read.range_loudness` |
| 228 | 移动音量推子 | 盲测完成 | 1、4、6 |  | `mixer_edit.volume_db` |
| 229 | 左右摆放声音 | 盲测完成 | 1、4 |  | `mixer_edit.pan` |
| 230 | 静音一条轨 | 盲测完成 | 4 |  | `mixer_edit.mute` |
| 231 | 单独听一条轨 | 盲测完成 | 4 |  | `mixer_edit.solo` |
| 232 | 解除所有独奏 | 盲测完成 | 4 | 目标轨已复查，未逐条复查所有轨。 | `mixer_edit.unsolo_all` |
| 233 | 解除所有静音 | 盲测完成 | 4 | 目标轨已复查，未逐条复查所有轨。 | `mixer_edit.unmute_all` |
| 234 | 准备录音 | 盲测完成 | 6 | 内部输入能开启。无输入时宿主可保持关闭。 | `mixer_edit.record_enable` |
| 235 | 打开或关闭轨道监听 | 盲测完成 | 6 | 这里只指 Cubase 的轨道输入监听。 | `mixer_edit.monitor` |
| 236 | 开关自动化读取 | 盲测完成 | 4 |  | `mixer_edit.automation_read` |
| 237 | 开关自动化写入 | 盲测完成 | 4 |  | `mixer_edit.automation_write` |
| 238 | 反转信号极性 | 盲测完成 | 4 |  | `mixer_edit.phase_invert` |
| 239 | 调节进入效果器前的音量 | 盲测完成 | 4 |  | `mixer_edit.pre_gain` |
| 240 | 切除低频 | 盲测完成 | 4 |  | `mixer_edit.pre_low_cut` |
| 241 | 切除高频 | 盲测完成 | 4 |  | `mixer_edit.pre_high_cut` |
| 242 | 临时改变混音 | 盲测完成 | 4 |  | `mixer_edit.temporary` |
| 243 | 归还临时改变的设置 | 盲测完成 | 4 |  | `mixer_edit.restore` |
| 244 | 让调制器带动旋钮 | 盲测完成 | 4 |  | `mixer_edit.mod.add` |
| 245 | 改变旋钮自动摆动的幅度 | 盲测完成 | 4 |  | `mixer_edit.mod.set` |
| 246 | 解除调制连接 | 盲测完成 | 4 |  | `mixer_edit.mod.remove` |
| 247 | 看能从哪录音 | 盲测完成 | 4、6 |  | `routing_read.input` |
| 248 | 看声音可以送到哪 | 盲测完成 | 4 |  | `routing_read.output` |
| 249 | 查看发送目标 | 盲测完成 | 4 |  | `routing_read.send` |
| 250 | 指定输入 | 盲测完成 | 4、6 |  | `routing_set.input` |
| 251 | 指定输出或编组 | 盲测完成 | 1、4、6 |  | `routing_set.output` |
| 252 | 连接效果发送 | 盲测完成 | 4 |  | `routing_set.send` |
| 253 | 开关发送 | 盲测完成 | 4 |  | `mixer_send_edit.enabled` |
| 254 | 调发送音量 | 盲测完成 | 4 |  | `mixer_send_edit.level_db` |
| 255 | 设置发送量是否随推子变化 | 盲测完成 | 4 |  | `mixer_send_edit.pre_fader` |
| 256 | 调整发送的左右位置 | 盲测完成 | 4 |  | `mixer_send_edit.pan` |
| 257 | 查看可接收音符的乐器 | 盲测完成 | 4、6 |  | `midi_routing_read.vst_instrument` |
| 258 | 查看电脑上的外部 MIDI 端口 | 盲测完成 | 4 |  | `midi_routing_read.mme` |
| 259 | 把音符送到指定乐器 | 盲测完成 | 4、6 |  | `midi_routing_set.vst_instrument` |
| 260 | 断开外部端口并设置音符通道 | 补测完成 | 4 | 输出通道设为 8，未连接外部硬件。 | `midi_routing_set.mme` |

<a id="area-8"></a>

### 8. 乐器、效果器与侧链

乐器把音符变成声音，效果器再调整声音。侧链能让底鼓一响，贝斯就自动让出一点音量。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 261 | 找效果器 | 盲测完成 | 4 |  | `plugins_search.effect` |
| 262 | 找乐器 | 盲测完成 | 4 |  | `plugins_search.instrument` |
| 263 | 找调制器 | 盲测完成 | 4 |  | `plugins_search.modulator` |
| 264 | 看插入效果链 | 盲测完成 | 4 |  | `plugins_read_slots.inserts` |
| 265 | 看已装的乐器 | 盲测完成 | 4 |  | `plugins_read_slots.instruments` |
| 266 | 看哪些调制器正在使用 | 盲测完成 | 4 |  | `plugins_read_slots.modulator` |
| 267 | 加载效果器 | 盲测完成 | 1、4、6 |  | `plugin_load.effect` |
| 268 | 加载乐器 | 盲测完成 | 4 |  | `plugin_load.instrument` |
| 269 | 加载调制器 | 盲测完成 | 4 |  | `plugin_load.modulator` |
| 270 | 移除效果器 | 盲测完成 | 4 |  | `plugin_remove.effect` |
| 271 | 移除乐器 | 盲测完成 | 4 |  | `plugin_remove.instrument` |
| 272 | 移除调制器 | 盲测完成 | 4 |  | `plugin_remove.modulator` |
| 273 | 查看插件槽开关 | 盲测完成 | 4 |  | `plugin_slot_control.inspect_controls` |
| 274 | 暂时跳过一个效果器 | 盲测完成 | 4 |  | `plugin_slot_control.set_bypass` |
| 275 | 查看插件是否在运行 | 盲测完成 | 4 |  | `plugin_slot_control.inspect_power` |
| 276 | 开关插件电源 | 盲测完成 | 4 |  | `plugin_slot_control.set_power` |
| 277 | 查看插件当前状态 | 盲测完成 | 4 |  | `plugin_slot_control.inspect_preset` |
| 278 | 保存当前效果设置 | 盲测完成 | 4 |  | `plugin_slot_control.save_snapshot` |
| 279 | 套用效果预设 | 盲测完成 | 4 |  | `plugin_slot_control.apply_preset` |
| 280 | 移动效果位置 | 盲测完成 | 4 |  | `plugin_slot_control.move` |
| 281 | 移到空槽 | 盲测完成 | 4 |  | `plugin_slot_control.move_to_empty` |
| 282 | 重排效果器 | 盲测完成 | 4 |  | `plugin_slot_control.reorder` |
| 283 | 恢复原顺序 | 盲测完成 | 4 |  | `plugin_slot_control.restore_order` |
| 284 | 查询旋钮及其实际单位 | 盲测完成 | 4 |  | `plugin_parameters_read` |
| 285 | 按赫兹或分贝等显示值调节 | 盲测完成 | 1、4 |  | `plugin_parameters_set.display` |
| 286 | 按从零到一的比例调节 | 盲测完成 | 4 |  | `plugin_parameters_set.normalized` |
| 287 | 查看侧链输入 | 盲测完成 | 4 |  | `sidechain_read` |
| 288 | 用一轨的声音控制另一轨的效果 | 盲测完成 | 4 |  | `sidechain_connect` |
| 289 | 查看通道内置处理模块 | 盲测完成 | 4 |  | `channel_strip_read` |
| 290 | 装入处理模块 | 盲测完成 | 4 |  | `channel_strip_edit.load_empty_module` |
| 291 | 替换模块 | 盲测完成 | 4 |  | `channel_strip_edit.replace_module` |
| 292 | 调节模块 | 盲测完成 | 4 |  | `channel_strip_edit.set_parameters` |
| 293 | 清空模块 | 盲测完成 | 4 |  | `channel_strip_edit.clear_module` |

<a id="area-9"></a>

### 9. 让旋钮跟着歌曲变化

自动化是一条随时间变化的线。比如让人声在副歌前慢慢变响，之后再恢复。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 294 | 看哪些通道参数可画曲线 | 盲测完成 | 4 |  | `automation_read.channel_keys` |
| 295 | 读取通道曲线 | 盲测完成 | 1、4、7 |  | `automation_read.channel_lane` |
| 296 | 读取插件曲线 | 盲测完成 | 6、7 | 读出 StudioEQ 的三个点，依次为 0、−2.6、0 dB。 | `automation_read.plugin_parameter` |
| 297 | 找到或准备参数曲线 | 盲测完成 | 6 | 测试时曲线已经存在。 | `automation_edit.ensure_lane` |
| 298 | 画音量曲线 | 盲测完成 | 1、2 |  | `automation_edit.channel_volume` |
| 299 | 画声像或静音曲线 | 盲测完成 | 1、2 |  | `automation_edit.channel_lane` |
| 300 | 画发送量曲线 | 盲测完成 | 4 |  | `automation_edit.send` |
| 301 | 画插件曲线 | 盲测完成 | 6 |  | `automation_edit.plugin_parameter` |
| 302 | 微调一个点 | 盲测完成 | 6 |  | `automation_edit.edit_point` |
| 303 | 批改不同的点 | 盲测完成 | 1、4 | 每个点可以给不同的新值。 | `automation_edit.edit_points` |
| 304 | 只删除指定点 | 盲测完成 | 1 |  | `automation_edit.delete_points` |
| 305 | 改变两点之间的弯曲方式 | 盲测完成 | 4 |  | `automation_edit.set_curve` |
| 306 | 整体平移或缩放一组点 | 盲测完成 | 4 |  | `automation_edit.offset_points` |

<a id="area-10"></a>

### 10. 音色制作与采样乐器

预设保存乐器或效果器的设置。波表是合成器用来发声的波形集合。机架可以在同一台采样器里装几件乐器。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 307 | 按名称找轨道预设并预览内容 | 盲测完成 | 6 | 读到分层与编组信息，未据此认定可以直接整组建轨。 | `track_preset.search` |
| 308 | 单独查询轨道预设细节 | 本轮未测 | — | 搜索结果里的预览单列。 | `track_preset.inspect` |
| 309 | 加载轨道预设 | 本轮未测 | — | 不计为已能按文件直接创建轨道。 | `track_preset.load` |
| 310 | 查询加载进度 | 本轮未测 | — | 本轮没有执行此操作。 | `track_preset.job` |
| 311 | 恢复预设输出连接 | 本轮未测 | — | 没有将预览中的连线当作实际连接。 | `track_preset.restore_outputs` |
| 312 | 加载音源音色 | 盲测完成 | 4 |  | `instrument_preset_load.load` |
| 313 | 记住原音色 | 盲测完成 | 4 |  | `instrument_preset_load.save_snapshot` |
| 314 | 恢复原音色 | 盲测完成 | 4 |  | `instrument_preset_load.restore_snapshot` |
| 315 | 完成需要等待的加载 | 本轮未测 | — | 没有专门制造需要等待的加载。 | `instrument_preset_load.finish_load` |
| 316 | 收起音色浏览器 | 本轮未测 | — | 未对用户窗口发关闭命令。 | `instrument_preset_load.close_browser` |
| 317 | 查看采样乐器机架 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.inspect` |
| 318 | 查看乐器控制 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.controls` |
| 319 | 加载采样乐器 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.load_slot` |
| 320 | 加载音色快照 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.load_snapshot` |
| 321 | 载入多乐器文件 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.load_multi` |
| 322 | 连接控制器 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.map_control` |
| 323 | 解除控制器映射 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.unmap_control` |
| 324 | 分配机架通道 | 本轮未测 | — | 机架控制单独列出。已加载单个乐器不能证明这项操作。 | `kontakt_rack.set_routing` |
| 325 | 查单个合成器用法 | 盲测完成 | 5、6 |  | `synth_patch.guide` |
| 326 | 重新载入并核对音色设置 | 盲测完成 | 5 |  | `synth_patch.reload_check` |
| 327 | 在合成器内部接线并保存 | 盲测完成 | 6 | 使用本机可用的 NEXUS 资源。 | `synth_patch.wire` |
| 328 | 查合成器可编辑范围 | 盲测完成 | 5 |  | `synth_patch.capabilities` |
| 329 | 从初始音色开始制作 | 盲测完成 | 5 |  | `synth_patch.init` |
| 330 | 查看音色结构与依赖 | 盲测完成 | 5、6 |  | `synth_patch.inspect` |
| 331 | 查合成器具体参数 | 盲测完成 | 5 |  | `synth_patch.params` |
| 332 | 预演音色修改 | 盲测完成 | 5 |  | `synth_patch.plan` |
| 333 | 局部修改并另存音色 | 盲测完成 | 5、6 |  | `synth_patch.edit` |
| 334 | 应用到乐器轨 | 盲测完成 | 5 |  | `synth_patch.apply` |
| 335 | 恢复原来音色 | 盲测完成 | 5 |  | `synth_patch.restore` |
| 336 | 创建音色备份 | 盲测完成 | 5 |  | `synth_patch.snapshot` |
| 337 | 比较两版音色 | 盲测完成 | 5 |  | `synth_patch.compare` |
| 338 | 导出音色 | 盲测完成 | 5 |  | `synth_patch.export` |
| 339 | 搜索波表或音色 | 盲测完成 | 5 |  | `synth_patch.search` |
| 340 | 预览声音素材 | 盲测完成 | 6 |  | `synth_patch.preview` |
| 341 | 让不同琴键播放不同采样 | 盲测完成 | 6 | 把采样分配到两个键区。 | `synth_patch.map` |
| 342 | 浏览预设库里的音色标签 | 盲测完成 | 5 | 验证了查询已有标签，未验证创建音色库。 | `synth_patch.bank` |
| 343 | 查找琶音图样文件 | 盲测完成 | 5 | 验证了查找，未验证编辑图样。 | `synth_patch.arp` |
| 344 | 用同一段音符比较声音 | 盲测完成 | 5 | 使用独立插件试听，不经过工程通道的混音效果。 | `synth_patch.audition` |
| 345 | 打开副本编辑器 | 本轮未测 | — | 未打开交互式副本编辑器。 | `synth_patch.editor` |
| 346 | 收回编辑器结果 | 本轮未测 | — | 未从编辑器接回结果。 | `synth_patch.editor_result` |

<a id="area-11"></a>

### 11. 导出、试听与核对文件

混音导出把整首歌放进一个声音文件。分轨导出把指定通道分开保存。就地渲染会在工程里生成新的音频片段。

| 编号 | 我想做什么 | 结果 | 轮次 | 例子或边界 | 查找线索 |
|---:|---|---|---|---|---|
| 347 | 将混音导出为声音文件 | 盲测完成 | 5、6 |  | `audio_export_render.mixdown_start` |
| 348 | 直接勾选通道导出分轨 | 盲测完成 | 5 | 以指定通道列表实导双声道文件，不依赖切静音。 | `audio_export_render.stems` |
| 349 | 从另一条连接查看导出进度 | 盲测完成 | 6 | 第二条连接看到了正在导出的同一任务。 | `audio_export_render.mixdown_status` |
| 350 | 继续查询未结束的导出 | 盲测完成 | 5 |  | `audio_export_render.mixdown_poll` |
| 351 | 向导出任务请求取消 | 本轮未测 | — | 同步导出期间不能保证能中途取消。 | `audio_export_render.mixdown_cancel` |
| 352 | 就地渲染成音频 | 盲测完成 | 5、6 |  | `audio_export_render.render_in_place` |
| 353 | 撤销刚才的就地渲染 | 盲测完成 | 6 | 撤回生成轨，恢复原片段的声音，音频文件保留。后续有新编辑时旧回执不会越过它。 | `audio_export_render.render_in_place_undo` |
| 354 | 记录导出前文件状态 | 盲测完成 | 5 |  | `wav_export_verify.baseline` |
| 355 | 核验导出结果 | 盲测完成 | 5 | 独立检查导出的帧数和文件摘要。 | `wav_export_verify.verify` |
| 356 | 检查声音文件格式和电平 | 盲测完成 | 5 |  | `wav_export_verify.inspect` |

[返回用途总表](#按用途查)
