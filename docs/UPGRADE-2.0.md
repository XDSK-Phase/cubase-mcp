# Cubase MCP 2.0.0 for Windows

**Cubase Pro 15.0.30.287 x64** · Public bridge `c503deea8bd70683` · Python `2.0.0` · [简体中文](#中文升级说明)

This is a source release for a specific build of Cubase 15. The package, native bridge and optional extensions have separate installation steps. Updating the repository leaves the bridge currently loaded in Cubase unchanged.

## Before upgrading

1. Keep your previous environment, MCP configuration and complete `native/build` directory for rollback. Finish pending operations with the original client. Keep the mailbox and recovery journal in place.
2. Use the `v2.0.0` sources in a clean working directory. Follow the [offline setup](../README.md#try-it-offline) in a new Python environment. The catalog and the SMF and Vital examples work without Cubase.
3. For live use, run `python scripts/check_host.py`. Compare the complete host fingerprint in the [build guide](../native/README.md). A product name or version string alone cannot establish compatibility.
4. Run `python native\build.py` in a Visual Studio x64 Native Tools command prompt. Verify `native/build/build.json`. The source ID should be `c503deea8bd70683`. Local DLL hashes can vary between compiles.
5. Save work and close Cubase and Nuendo. Follow the [installer procedure](../native/INSTALL.md). Run `-Action Check` before installing. For an existing installation owned by this installer, disable it with `-Action Uninstall` before installing the new build. If the installed file has a different owner, use that installation's maintenance procedure.
6. At the Hub run `python scripts/connection.py --host` from the new environment. Compare the loaded build with your local build, then reconnect the client using the new Python path. Try a [small test project](TESTING.md#midi-copy). The usual save workflow does not need a close and reopen cycle.

To roll back, close the hosts, disable the matching installation with the same installer, point `-Action Install -BuildDir` at your previous build directory and restore the previous Python environment and configuration. Check the loaded build at the Hub before resuming work.

**If only Python was updated**, the 1.3.0 and 1.3.1 bridges can return pre-roll and post-roll durations in the Punch fields. The new client flags those snapshots with `punch_warning` and leaves the Punch comparison unverified. Check Punch in Cubase until both components are updated.

## What to update in a client

| Operation | Behavior in 2.0 |
| --- | --- |
| Inspect a project | `project_overview(brief=true)` omits the full mixer and insert inventory. `identity_only=true` is smaller. A path only tells you where the project lives. Use `modified` for unsaved changes. A null value means unknown. |
| Save | `project_save` still defaults to a copy. Use `mode="save"` for the active file. After a copy, an unsaved source should still show its own pending edits. |
| Play or pause during a batch | A detected playback handoff defers stale transport actions. Ordinary reads and independent edits can continue. A project switch, a recording transition or an uncertain write has separate consequences. A render can still occupy the Cubase thread. |
| Inspect or undo changes | `project_history` distinguishes project and MixConsole history. Follow the returned scope and current group. A folded batch can have one undo step and recording can absorb a change into the take. Preserve request IDs as decimal strings. |
| Move inserts | When a move provides `restore_order`, send that object as arguments to `plugin_slot_control` to reverse the move while the rack matches. The action moves inserts back. It does not walk past intervening mixer history. |
| MIDI | `part_create` allows overlaps by default. Pass `allow_overlap=false` for a clear interval. Page note, CC and other controller reads. Specify `track` or `part_at` to distinguish repeated part names. |
| Audio | `arrangement_read` separates a muted event from a muted channel and lists children of Audio Parts. Use full child IDs for the advertised editable properties. If deletion stops partway, inspect `deleted_event_ids`, `failed_batch` and `not_sent_event_ids` before issuing any new request. |
| Automation | `automation_edit` defaults to `receipt="changes"`. Use `"full"` for the lane, `"ids"` or `"summary"` to keep results short. `edit_points` can update values, positions and supported curve shapes by point ID. |
| Meters and stems | `offline_fallback=false` suppresses extra fallback renders on meter queries. `audio_export_render` accepts `channel_limit` for a break between WAV files. See [printing in pages](INTERACTION.md). |
| Diagnostics | Check [saved results](RECEIPTS.md) by request ID or scan a group of saved receipts offline. Tracing is optional and disabled by default. |

The standard profiles still expose **49 / 81 / 84** tools. Read-only hints for tools with side effects can change even when the tool name is unchanged. Regenerate cached contracts from the actual server or compare [the full catalog](tools.full.json). The optional [listening extension](../extensions/codex-listen/README.md) remains separate.

## Scope

See [measurements and limitations](VALIDATION.md). Ordinary MIDI-track volume and pan automation, native Chord Track editing and some shared-copy and Note Expression transformations are outside the verified surface. A plug-in state or a completed render does not establish musical quality. No proprietary application, plug-in, sample, project or prebuilt bridge is included.

## 中文升级说明

本版对应 **Windows x64 的 Cubase Pro 15.0.30.287**，公开版桥接编号为 `c503deea8bd70683`。这是工具版本 2.0.0，不代表支持 Cubase 16。

1. 先保存旧环境、客户端配置和整个 `native/build` 目录，用旧客户端处理仍未结束的请求。保留本机通信目录和恢复记录。
2. 用新目录和新 Python 环境按[中文说明](../README.zh-CN.md)安装。只用 MIDI 文件和离线预设工具时无需编译原生桥。
3. 需要连接 Cubase 时，先核对宿主指纹，在 Visual Studio x64 工具命令行执行 `python native\build.py`。检查 `native/build/build.json` 的编号。
4. 保存工程并正常退出 Cubase 和 Nuendo，按[安装指南](../native/INSTALL.md)先运行 `Check`。只有安装器认领且未被改动的旧组件才由它卸载。安装后从空 Hub 核对实际载入的编号，重连到新 Python 环境。
5. 需要退回上一版时，关掉宿主，卸载本次安装，用 `-BuildDir` 指向保留的旧构建目录，并恢复旧客户端与配置。

这一版允许你在助手工作时接手播放。工具检测到接手后，只放弃已过期的走带动作，普通读写仍可继续。工程切换、录音状态改变和写入结果未知会分别处理。原生同步渲染仍可能暂停画面。

如果只升级 Python，旧版 1.3 桥可能会把预卷和后卷时长填到 Punch 进出点字段。客户端会提示 `punch_warning`。在桥接升级前请以 Cubase 的实际录音进出点为准。

普通 MIDI 块允许重叠。保存副本保留原工程的未保存状态。批量改自动化可以只返回改动，分轨导出可在文件之间停下。工程撤销与混音台撤销分开查询。遇到不确定的写入，请保留原始请求号，用 [回执诊断](RECEIPTS.md) 定位已提交的部分，避免把成功的步骤重复执行。
