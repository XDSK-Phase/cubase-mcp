# Installing the Cubase 16 bridge on Windows

This installer manages one local source build of **Cubase 16.0.5.174 x64**. It does not inspect or modify the Cubase executable, launch a host, change preferences, update the Python client, configure an MCP service or request elevation. Run it from a trusted source checkout. Build with normal user permissions first. Review the local source, scripts and build output before using administrator rights.

### Build from a clean checkout

From `cubase16/native` in an x64 Native Tools Command Prompt for Visual Studio, use MSVC, the Windows SDK and 64-bit Python 3.12 or newer in a dedicated environment. Keep Python optimization off. The output directory must be new and outside `src`.

```text
python -m pip install -r requirements-build.txt
python build.py
```

For an update from a new revision, use `python build.py --out build-next` if `build` already exists, then pass `-BuildDir .\build-next` to both Check and Update from that revision's native directory. `python build.py --check-sources` by itself does not produce a DLL.

### 1. Preview the change

Use 64-bit Windows PowerShell 5.1 or PowerShell 7 on Windows. Run these examples from `cubase16/native`. The default action is a read-only check. To use a different local build output, pass the same `-BuildDir` to both Check and Install or Update. The component destination is fixed.

```powershell
.\install.ps1 -Action Check
.\install.ps1 -Action Check -InstalledOnly
```

Check compares `build/CodexMultiBridge16.dll`, `build/multi_bridge16.manifest.json`, `build/build.json` and `src/host16/host16_trial.hpp`. It checks the formal 16 variant, source fingerprint, build ID embedded in the DLL, the formal header and the recorded file hashes. This detects inconsistent files. It cannot authenticate a source tree or someone else's binary. Use the DLL you built here. HostChecked is false. Verify the exact Cubase version independently before installation.

The installer manages only these two active names under the Windows Common Program Files folder in `Steinberg\Shared Components`.

- `CodexMultiBridge16.dll`
- `CodexMultiBridge16.private-install.json`

A backup has a unique 32-character lowercase hexadecimal ID and two inactive names ending in `.dll.disabled` and `.json.disabled`. Candidate files end in `.pending`. A short-lived `CodexMultiBridge16.private-transition.json` records a change in progress. The installer never adopts an existing DLL without its matching installation receipt. If you previously deployed a development or manual build, keep that copy and follow its original removal procedure first. Do not substitute a receipt or rename the Cubase 15 component.

### 2. Install or update

Save your projects. Close all Cubase and Nuendo hosts, and leave them closed until the command returns. In an administrator PowerShell, navigate back to the same trusted source checkout and choose one action.

```powershell
# First installation
.\install.ps1 -Action Install
```

```powershell
# Replace only a matching installation made by this installer
$change = .\install.ps1 -Action Update
$change
```

The script reports a transition ID before moving the first file. Record the previous and installed build IDs and the BackupId after completion. An identical candidate leaves the installation intact. An update retains the old pair before publishing the new one. Keep the matching prior Python environment and client release separately.

### 3. Check the loaded bridge

A successful file operation does not prove that the host loaded that build. Start the supported Cubase 16 version manually in an empty Hub. Use the corresponding 16 client and the mailbox below. The installer neither creates nor clears the mailbox.

```text
%LOCALAPPDATA%\Cubase MCP\cubase-internals\hosts\c16_0_5_174
```

In the 16 client, use `cubase_status`. Compare the reported host version, PID and bridge build ID to the intended instance and InstalledBuild. Do not proceed to project edits if they differ. When also using Cubase 15, keep its original bridge, receipt, client and mailbox unchanged. Check each client against its own host. The 16 installer never moves or searches for the 15 pair.

### 4. Roll back or uninstall

Save work and close the hosts again for changes. To restore a previous pair, use its ID from a prior update or uninstall. No build folder is needed. The backup is preserved and any displaced, owned installation gets a fresh backup ID.

```powershell
$backup = '<replace with the 32-character BackupId>'
$preview = .\install.ps1 -Action Check -BackupId $backup
$preview
# Run this separately after verifying CanRestore and the expected CandidateBuild.
.\install.ps1 -Action Rollback -BackupId $backup
```

To revert a first installation or disable this bridge, run the following command. Keep its BackupId if you want to restore it later. The command does not delete projects, logs, settings or any other bridge.

```powershell
.\install.ps1 -Action Uninstall
```

Switch back to the corresponding client separately. Repeat the empty Hub check after restoring a bridge.

### If a change is interrupted

Keep all hosts closed. Wait for any running installer to finish. Preserve the active DLL and receipt, backups, transition record and pending files. On an ordinary error the installer checks the entire layout against the saved record and each move it completed. If they disagree, it stops without removing the record or candidate. If they agree, it checks the files again after each reversal. A power loss, file lock or another writer can interrupt that process.

1. Run `$state = .\install.ps1 -Action Check -InstalledOnly`, then print `$state` and `$state.Active`. DllPresent and ReceiptPresent are independent. ReceiptRecognized identifies a receipt format. Only Verified confirms the pair. No file changes are made by Check.
2. If RecoveryIssue is set, or the transition file exists but there is no valid RecoveryId, keep the hosts closed. Keep all files and check with the original installer. Otherwise, if a RecoveryId appears, run `.\install.ps1 -Action Check -BackupId $state.RecoveryId`. Inspect RecoveryAction and RecoveryStep. A partial operation can have a valid rollback even when its disabled backup is incomplete. CanRecover requires the exact recorded positions and matching contents of **all** old and new components.
3. Only if CanRecover is true and you intend to **undo this interrupted change**, use `.\install.ps1 -Action Rollback -BackupId $state.RecoveryId` with administrator rights. This reverses the recorded moves. A first installation returns to an empty slot. An earlier owned pair returns to its active names. The candidate stays inactive under its numbered pending names. This action never completes an interrupted installation for you.
4. With no transition in progress, use the normal backup procedure only when CanRestore is true. A partial installation without a matching transition, an unrecognized receipt, an unexpected file, or changed bytes needs manual review through the original installer. Do not fabricate a receipt, rename files or remove the transition record to force recovery.

Verify the resulting pair with `-Action Check -InstalledOnly` before starting Cubase. Rollback does not switch the Python environment or change the journal.
