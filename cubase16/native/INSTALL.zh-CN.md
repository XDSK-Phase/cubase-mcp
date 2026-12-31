# Windows 上安装 Cubase 16 桥

只适用于 **Cubase 16.0.5.174 x64**。先自行核对宿主的完整版本，从可信源码以普通用户权限完成本地构建。安装器只处理 16 桥和配套收据，不检查宿主程序文件，不启动或关闭 Cubase，不改偏好、客户端或 MCP 配置，也不会自动请求管理员权限。

## 从干净源码构建

在 Visual Studio 的 x64 Native Tools 命令提示符进入 `cubase16/native`，准备 MSVC、Windows SDK 及独立环境中的 64 位 Python 3.12 或更新版，不启用 Python 优化。构建目录必须位于 `src` 之外且尚未存在。

```text
python -m pip install -r requirements-build.txt
python build.py
```

换版时若已经有 `build`，改用 `python build.py --out build-next`。随后从本次源码的 native 目录检查和更新，两次都传 `-BuildDir .\build-next`。`python build.py --check-sources` 单独运行时只核对源码，不生成可安装 DLL。

## 查看本地构建和现有安装

以下命令在 `cubase16/native` 目录运行，使用 64 位 Windows PowerShell 5.1 或 Windows 版 PowerShell 7。默认动作为只读检查。构建在别处时，检查和安装或更新均传相同的 `-BuildDir` 本地目录。

```powershell
.\install.ps1 -Action Check
.\install.ps1 -Action Check -InstalledOnly
```

第一条比对 `build/CodexMultiBridge16.dll`、`build/multi_bridge16.manifest.json`、`build/build.json` 和 `src/host16/host16_trial.hpp`。它可以发现混入其他版本、文件摘要不符或使用试验开关等问题。文件相符不能证明来源可信。第二条只看是否有本安装器可识别的 16 桥。

共享目录为 Windows 的 Common Program Files 下的 `Steinberg\Shared Components`。本安装器只管理这一对活动文件。

- `CodexMultiBridge16.dll`
- `CodexMultiBridge16.private-install.json`

如果已有旧 16 桥但没有匹配的安装收据，或文件已经变动，脚本会停止。保留原件并沿用当初的安装渠道处理。不要补写收据、移走 15 桥或把 15 改名成 16。

## 安装或更新

先保存工作并关闭所有 Cubase 和 Nuendo。检查过源码、安装脚本和目标后，手动以管理员身份打开 PowerShell，回到相同目录，按情况执行其中一条。

```powershell
# 首次安装
.\install.ps1 -Action Install

# 更新本安装器已管理的 16 桥
.\install.ps1 -Action Update
```

更新前的桥和收据会保留在同一目录，采用 `CodexMultiBridge16.<编号>.dll.disabled` 和 `CodexMultiBridge16.<编号>.json.disabled` 两个名称。第一次移动前会显示本次编号。完成后请记下输出的 BackupId、PreviousBuild 和 InstalledBuild，并保留与旧桥对应的 Python 客户端。相同版本且文件一致时不会重复操作。

手动启动对应版本的 Cubase 到空白 Hub。确认 16 客户端使用独立目录 `%LOCALAPPDATA%\Cubase MCP\cubase-internals\hosts\c16_0_5_174`，通过 `cubase_status` 核对进程、版本和实际构建号。安装器的 HostChecked 为假，InstalledBuild 只说明文件已在目标位置。核对不一致时先不要写入工程。15 客户端、安装收据及其工作目录继续独立使用。

## 回退或卸载

改动前同样先保存工作并关闭宿主。用先前返回的 32 位小写十六进制编号预览并恢复旧版，无需重新构建。原备份继续保留，如有本安装器管理的当前版本，也会另行备份。

```powershell
$backup = '<改为实际的 BackupId>'
$preview = .\install.ps1 -Action Check -BackupId $backup
$preview
# 确认 CanRestore 为真，CandidateBuild 是要恢复的版本之后，再单独执行这条。
.\install.ps1 -Action Rollback -BackupId $backup
```

撤销首次安装或暂时停用时，运行以下命令，保留输出的 BackupId 以便日后恢复。工程、日志、设置和 15 桥均不变。

```powershell
.\install.ps1 -Action Uninstall
```

恢复旧桥后另行切回配套客户端，并再次在空白 Hub 验证。

## 意外中断

先保持 Cubase 和 Nuendo 关闭，确认先前的安装脚本已经停止。保留活动文件、备份、暂存文件和本次操作的 `CodexMultiBridge16.private-transition.json`。常规失败时，脚本会核对全部文件、记录和已完成的移动。三者匹配才会按相反顺序还原，每一步之后重新核实。一旦发现差异，立即停止并保留操作记录和候选。

1. 运行 `$state = .\install.ps1 -Action Check -InstalledOnly`，查看 `$state` 和 `$state.Active`。DllPresent 和 ReceiptPresent 分别表示文件是否存在。ReceiptRecognized 表示收到本安装器格式的收据。只有 Verified 才说明配套文件已核实。
2. 若 RecoveryIssue 非空，或有中断记录却没有有效 RecoveryId，请保持宿主关闭，保留全部文件并按原安装渠道核实。否则，有 RecoveryId 时，运行 `.\install.ps1 -Action Check -BackupId $state.RecoveryId`。核对 RecoveryAction 和 RecoveryStep。即使只移走了旧 DLL，若两套文件的全部位置和内容都能对上记录，也可能恢复。此时看 CanRecover。
3. 只有 CanRecover 为真且确实要撤回本次中断的操作时，才使用管理员权限运行 `.\install.ps1 -Action Rollback -BackupId $state.RecoveryId`。首次安装退回空位，更新则还原之前的活动文件。候选保留在本次编号对应的 `.pending` 文件中，不会自动补装，也不会重复安装。
4. 没有进行中的操作时，只在 CanRestore 为真时按正常备份流程回退。若缺少记录、误删一件、收据不明或内容改变导致查验不通过，先保留现场并按原安装渠道核实。不要为强制恢复而伪造收据、改名或移除中断记录。

重新运行 `-Action Check -InstalledOnly` 核实结果后，再启动宿主。回退不会切换 Python 环境或改动已有日志。
