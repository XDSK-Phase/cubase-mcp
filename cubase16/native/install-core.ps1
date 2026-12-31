# Internal helpers for install.ps1. No host discovery, process control or configuration.
# The public entry point supplies a fixed directory. No path is taken from a receipt.
Set-StrictMode -Version Latest

function Test-Bridge16HostName([string]$Name) {
    # ProcessName omits the extension. Both Cubase15 and Cubase 16 are real names.
    return ($Name -match '^(?:Cubase|Nuendo)(?: ?\d+(?:\.\d+)*)?$')
}

function Resolve-Bridge16Folder([string]$Path) {
    if (-not $Path -or $Path -match '^(?:[\\/]{2}|[^\\/]+::)') { throw 'Expected a local folder.' }
    $full = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
    if ($full -notmatch '^[A-Za-z]:[\\/]' -or [IO.DriveInfo]::new($full.Substring(0,3)).DriveType -eq 'Network') {
        throw 'Expected a local Windows folder.'
    }
    $dir = [IO.DirectoryInfo]::new($full)
    for ($p = $dir; $null -ne $p; $p = $p.Parent) {
        if (-not $p.Exists -or ($p.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Missing folder or redirect in path: $p"
        }
    }
    return $dir.FullName
}

function Test-Bridge16File([string]$Path) {
    try { $attributes = [IO.File]::GetAttributes($Path) }
    catch [IO.FileNotFoundException] { return $false }
    if (($attributes -band [IO.FileAttributes]::Directory) -or ($attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular file: $Path"
    }
    return $true
}

function Get-Bridge16Bytes([string]$Path) {
    if (-not (Test-Bridge16File $Path)) { throw "Missing file: $Path" }
    return ,([IO.File]::ReadAllBytes($Path))
}

function Get-Bridge16Digest([byte[]]$Bytes) {
    $alg = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($alg.ComputeHash($Bytes)).Replace('-','').ToLowerInvariant() }
    finally { $alg.Dispose() }
}

function Read-Bridge16Object([byte[]]$Bytes) {
    $text = [Text.UTF8Encoding]::new($false,$true).GetString($Bytes).TrimStart([char]0xfeff)
    if ($text -notmatch '^\s*\{') { throw 'Expected one JSON object.' }
    return ($text | ConvertFrom-Json -ErrorAction Stop)
}

function Assert-Bridge16BuildFields($Record) {
    foreach ($field in @('format','variant')) {
        $value = $Record.$field
        if ($value -isnot [int] -and $value -isnot [long]) { throw "Expected an integer: $field" }
    }
    if ($Record.format -ne 1 -or $Record.variant -ne 16) { throw 'Not a 16 build receipt (format 1).' }
    $expected = @{
        host = '\A16\.0\.5\.174\z'
        branch = '\Aformal\z'
        dll = '\ACodexMultiBridge16\.dll\z'
        build_id = '\A[0-9a-f]{16}\z'
        dll_sha256 = '\A[0-9a-f]{64}\z'
        manifest_sha256 = '\A[0-9a-f]{64}\z'
    }
    foreach ($key in $expected.Keys) {
        if ($Record.$key -isnot [string] -or $Record.$key -cnotmatch $expected[$key]) {
            throw "Invalid local build field: $key"
        }
    }
    if ($null -ne $Record.PSObject.Properties['trial'] -and
        ($Record.trial -isnot [bool] -or $Record.trial)) { throw 'Unexpected trial flag.' }
}

function Assert-Bridge16Content([byte[]]$Bytes,$Record) {
    if ((Get-Bridge16Digest $Bytes) -cne $Record.dll_sha256 -or
        -not [Text.Encoding]::ASCII.GetString($Bytes).Contains($Record.build_id)) {
        throw 'DLL digest or embedded build ID mismatch.'
    }
}

function Read-Bridge16Ticket([byte[]]$Bytes) {
    $r = Read-Bridge16Object $Bytes
    if ($r.owner -isnot [string] -or $r.owner -cne 'cubase-mcp/source-install16/v1') { throw 'Owner mismatch.' }
    Assert-Bridge16BuildFields $r
    return $r
}

function Read-Bridge16Build([string]$BuildDir,[string]$SourceRoot) {
    $dir = Resolve-Bridge16Folder $BuildDir
    $hostDir = Resolve-Bridge16Folder (Join-Path $SourceRoot 'host16')
    $b = Read-Bridge16Object (Get-Bridge16Bytes (Join-Path $dir 'build.json'))
    Assert-Bridge16BuildFields $b
    $json = Get-Bridge16Bytes (Join-Path $dir 'multi_bridge16.manifest.json')
    if ((Get-Bridge16Digest $json) -cne $b.manifest_sha256) { throw 'Manifest digest mismatch.' }
    $m = Read-Bridge16Object $json
    if (($m.variant -isnot [int] -and $m.variant -isnot [long]) -or $m.variant -ne 16 -or
        $m.artifact -isnot [string] -or $m.artifact -cne 'multi_bridge16.manifest' -or
        $m.dll -isnot [string] -or $m.dll -cne $b.dll -or
        $m.build_id -isnot [string] -or $m.build_id -cne $b.build_id -or
        $m.source_fingerprint -isnot [string] -or $m.source_fingerprint -cne $b.build_id -or
        $m.build_id15 -isnot [string] -or $m.build_id15 -cnotmatch '\A[0-9a-f]{16}\z' -or
        $m.build_id15 -ceq $b.build_id) { throw 'Not the matching variant 16 manifest.' }

    $header = Get-Bridge16Bytes (Join-Path $hostDir 'host16_trial.hpp')
    $text = [Text.UTF8Encoding]::new($false,$true).GetString($header)
    $inputHash = $m.inputs.'host16/host16_trial.hpp'
    if ($inputHash -isnot [string] -or $inputHash -cne (Get-Bridge16Digest $header).Substring(0,16) -or
        $text -cnotmatch '(?m)^[ \t]*constexpr[ \t]+bool[ \t]+kOn[ \t]*=[ \t]*false[ \t]*;' -or
        $text -cmatch '(?m)^[ \t]*#[ \t]*define[ \t]+HOST16_TRIAL[ \t]+1\b') {
        throw 'The build must use the formal host16_trial.hpp from this source checkout.'
    }
    $dll = Join-Path $dir 'CodexMultiBridge16.dll'
    $bytes = Get-Bridge16Bytes $dll
    Assert-Bridge16Content $bytes $b
    return [pscustomobject]@{ Path=$dll; Build=$b }
}

function Read-Bridge16Pair([string]$Dll,[string]$Ticket) {
    $exists = Test-Bridge16File $Dll
    $receipt = Test-Bridge16File $Ticket
    if (-not $exists -and -not $receipt) { return $null }
    if (-not ($exists -and $receipt)) {
        throw 'Incomplete or unmanaged 16 installation. Keep it and use its original installer.'
    }
    $raw = Get-Bridge16Bytes $Ticket
    try {
        $r = Read-Bridge16Ticket $raw
        Assert-Bridge16Content (Get-Bridge16Bytes $Dll) $r
    } catch {
        throw "Changed or unmanaged 16 installation. Use its original installer. $($_.Exception.Message)"
    }
    return [pscustomobject]@{ Path=$Dll; Build=$r; TicketHash=(Get-Bridge16Digest $raw) }
}

function Write-Bridge16Stage([string]$Path,[byte[]]$Bytes) {
    $stream = [IO.File]::Open($Path,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
    try { $stream.Write($Bytes,0,$Bytes.Length); $stream.Flush($true) }
    finally { $stream.Dispose() }
}

function Move-Bridge16File([string]$From,[string]$To,[string]$Hash,$Moves) {
    if ((Get-Bridge16Digest (Get-Bridge16Bytes $From)) -cne $Hash) { throw "Changed before move: $From" }
    # The two-argument overload never replaces another file.
    [IO.File]::Move($From,$To)
    if ($null -ne $Moves) { $Moves.Add([pscustomobject]@{ From=$From; To=$To; Hash=$Hash }) }
}

# One exclusive marker per 16 installation. No user paths or commands in this record.
function New-Bridge16Record([string]$Id,[string]$Action,$Before,$After) {
    $note = [ordered]@{ owner='cubase-mcp/source-install16/move/v1'; id=$Id; action=$Action; old=$null; next=$null }
    if ($Before) { $note.old = @{dll=$Before.Build.dll_sha256; ticket=$Before.TicketHash} }
    if ($After) { $note.next = @{dll=$After.Build.dll_sha256; ticket=$After.TicketHash} }
    return ,([Text.Encoding]::UTF8.GetBytes(($note | ConvertTo-Json -Compress)))
}

function Get-Bridge16Record([byte[]]$Raw) {
    $note = Read-Bridge16Object $Raw
    if ($note.owner -isnot [string] -or $note.owner -cne 'cubase-mcp/source-install16/move/v1' -or
        $note.id -isnot [string] -or $note.id -cnotmatch '\A[0-9a-f]{32}\z' -or
        $note.action -isnot [string] -or $note.action -notin @('Install','Update','Uninstall','Rollback') -or
        ($note.action -eq 'Install' -and $null -ne $note.old) -or
        ($note.action -in @('Update','Uninstall') -and $null -eq $note.old) -or
        (($note.action -eq 'Uninstall') -ne ($null -eq $note.next))) { throw 'Unknown 16 transition record.' }
    foreach ($side in @($note.old,$note.next)) {
        if ($null -eq $side) { continue }
        if ($side -isnot [pscustomobject] -or $side.dll -isnot [string] -or $side.ticket -isnot [string] -or
            $side.dll -cnotmatch '\A[a-f0-9]{64}\z' -or $side.ticket -cnotmatch '\A[a-f0-9]{64}\z') {
            throw 'Incomplete 16 transition record.'
        }
    }
    return $note
}

function Get-Bridge16Plan([string]$Dir,$Note) {
    # Only the exact six file positions for the one recorded operation are inspected.
    # A file in an unexpected slot disqualifies recovery, even if the other hashes match.
    $root = Join-Path $Dir 'CodexMultiBridge16'
    $prefix = $root+'.'+$Note.id
    $dll = "$root.dll"
    $ticket = "$root.private-install.json"
    $slots = @($dll,$ticket,"$prefix.dll.disabled","$prefix.json.disabled","$prefix.dll.pending","$prefix.json.pending")
    $present = @($slots | Where-Object { Test-Bridge16File $_ })
    $place = @{}
    $steps = [Collections.Generic.List[object]]::new()
    if ($null -ne $Note.old) {
        $place.oldDll=$dll; $place.oldTicket=$ticket
        $steps.Add(@{ Name='old_dll_disabled'; Role='oldDll'; From=$dll; To=$slots[2]; Hash=$Note.old.dll })
        $steps.Add(@{ Name='old_pair_disabled'; Role='oldTicket'; From=$ticket; To=$slots[3]; Hash=$Note.old.ticket })
    }
    if ($null -ne $Note.next) {
        $place.newDll=$slots[4]; $place.newTicket=$slots[5]
        $steps.Add(@{ Name='new_ticket_only'; Role='newTicket'; From=$slots[5]; To=$ticket; Hash=$Note.next.ticket })
        $steps.Add(@{ Name='new_pair_active'; Role='newDll'; From=$slots[4]; To=$dll; Hash=$Note.next.dll })
    }
    for ($i=0; $i -le $steps.Count; $i++) {
        if ($present.Count -eq $place.Count -and @($present | Where-Object { $_ -notin $place.Values }).Count -eq 0) {
            foreach ($role in @('old','new')) {
                if (-not $place.ContainsKey($role+'Dll')) { continue }
                $expected = if ($role -eq 'old') { $Note.old } else { $Note.next }
                $pair = Read-Bridge16Pair $place[$role+'Dll'] $place[$role+'Ticket']
                if ($null -eq $pair -or $pair.TicketHash -cne $expected.ticket -or
                    $pair.Build.dll_sha256 -cne $expected.dll) { throw 'Files no longer match the recorded transition.' }
            }
            $label = if ($i -eq 0) { 'prepared' } else { $steps[$i-1].Name }
            return [pscustomobject]@{ Step=$label; Count=$i; Steps=$steps }
        }
        if ($i -lt $steps.Count) { $place[$steps[$i].Role]=$steps[$i].To }
    }
    throw 'The active, staged or disabled names conflict with the recorded 16 transition. Preserve all files.'
}

function Get-Bridge16PairInfo([string]$Dll,[string]$Ticket) {
    $info=[ordered]@{ DllPresent=$null; ReceiptPresent=$null; ReceiptRecognized=$false; ReceiptHash=$null
                     DllHash=$null; Verified=$false; Build=$null; Issue=$null }
    try {
        $info.DllPresent=Test-Bridge16File $Dll
        $info.ReceiptPresent=Test-Bridge16File $Ticket
        if (-not $info.ReceiptPresent) {
            if ($info.DllPresent) { $info.Issue='missing_receipt' }
        } else {
            $raw=Get-Bridge16Bytes $Ticket
            $info.ReceiptHash=Get-Bridge16Digest $raw
            $r=Read-Bridge16Ticket $raw
            $info.ReceiptRecognized=$true
            if (-not $info.DllPresent) {
                $info.Issue='missing_dll'
            } else {
                $data=Get-Bridge16Bytes $Dll
                $info.DllHash=Get-Bridge16Digest $data
                Assert-Bridge16Content $data $r
                $info.Build=$r.build_id
                $info.Verified=$true
            }
        }
    } catch { $info.Issue=$_.Exception.Message }
    return [pscustomobject]$info
}

function Get-Bridge16Diagnostic([string]$Dir,[string]$Marker,[string]$BackupId) {
    $root=Join-Path $Dir 'CodexMultiBridge16'
    $active=Get-Bridge16PairInfo "$root.dll" "$root.private-install.json"
    $report=[ordered]@{
        Action='Check'; Changed=$false; HostChecked=$false; Target="$root.dll"; Host='16.0.5.174'
        MailboxSuffix='hosts\c16_0_5_174'; Active=$active; InstalledBuild=$active.Build
        InstalledSha256=$(if ($active.Verified) { $active.DllHash })
        BackupId=$BackupId; Backup=$null; CandidateBuild=$null; CandidateSha256=$null
        RecoveryId=$null; RecoveryAction=$null; RecoveryStep=$null; RecoveryIssue=$null
        CanRestore=$false; CanInstall=$false; CanRecover=$false
    }
    if ($BackupId) {
        $prefix = "$root.$BackupId"
        $backup=Get-Bridge16PairInfo "$prefix.dll.disabled" "$prefix.json.disabled"
        $report.Backup=$backup
        if ($backup.Verified) {
            $report.CandidateBuild=$backup.Build
            $report.CandidateSha256=$backup.DllHash
        }
    }
    try {
        if (Test-Bridge16File $Marker) {
            $record=Get-Bridge16Record (Get-Bridge16Bytes $Marker)
            $report.RecoveryId=$record.id
            $report.RecoveryAction=$record.action
            $report.RecoveryStep=(Get-Bridge16Plan $Dir $record).Step
            if ($BackupId -and $record.id -cne $BackupId) { throw 'The specified ID is not the interrupted operation.' }
            $report.CanRecover=$true
        } elseif (-not $active.Issue) {
            $report.CanRestore=[bool]($report.Backup -and $report.Backup.Verified)
            $report.CanInstall=-not $active.DllPresent
        }
    } catch { $report.RecoveryIssue=$_.Exception.Message }
    return [pscustomobject]$report
}

function Clear-Bridge16Record([string]$Dir,[string]$Marker,[byte[]]$Original) {
    if ((Resolve-Bridge16Folder $Dir) -cne $Dir -or
        (Get-Bridge16Digest (Get-Bridge16Bytes $Marker)) -cne (Get-Bridge16Digest $Original)) {
        throw 'Transition record changed. Preserve all files and review the installation.'
    }
    [IO.File]::Delete($Marker)
}

# A normal exception and a later explicit recovery must agree on the same
# complete set of files. During a live call, the recorded moves must agree too.
function Restore-Bridge16Prefix([string]$Dir,$Note,[int]$ExpectedCount,$Ledger=$null) {
    if ((Resolve-Bridge16Folder $Dir) -cne $Dir) { throw 'Component directory changed.' }
    for ($n=$ExpectedCount; $n -ge 0; $n--) {
        $plan=Get-Bridge16Plan $Dir $Note
        if ($plan.Count -ne $n) { throw 'Transition changed. Review the current state.' }
        if ($null -ne $Ledger) {
            if ($Ledger.Count -ne $ExpectedCount) { throw 'Move history changed.' }
            for ($i=0; $i -lt $n; $i++) {
                $step=$plan.Steps[$i]
                $actual=$Ledger[$i]
                if ($actual.From -cne $step.From -or $actual.To -cne $step.To -or $actual.Hash -cne $step.Hash) {
                    throw 'Move history does not match the recorded file layout.'
                }
            }
        }
        if ($n -eq 0) { return } # All original and staged files verified in their initial positions.
        $move=$plan.Steps[$n-1]
        Move-Bridge16File $move.To $move.From $move.Hash $null
    }
}

function Undo-Bridge16Transition([string]$Dir,[string]$Marker,[string]$BackupId,[scriptblock]$Guard) {
    # Do not finish an interrupted install. Roll back only a matching prefix of the original moves.
    $raw=Get-Bridge16Bytes $Marker
    $note=Get-Bridge16Record $raw
    if ($BackupId -cne $note.id) { throw 'The specified ID is not the interrupted operation.' }
    $initial=Get-Bridge16Plan $Dir $note
    & $Guard
    if ((Resolve-Bridge16Folder $Dir) -cne $Dir) { throw 'Component directory changed.' }
    $handle=[IO.File]::Open($Marker,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::None)
    try {
        $hash=[Security.Cryptography.SHA256]::Create()
        try { $lockedHash=[BitConverter]::ToString($hash.ComputeHash($handle)).Replace('-','').ToLowerInvariant() }
        finally { $hash.Dispose() }
        if ($lockedHash -cne (Get-Bridge16Digest $raw)) { throw 'Transition record changed.' }
        & $Guard
        Restore-Bridge16Prefix $Dir $note $initial.Count
    } finally { $handle.Dispose() }
    Clear-Bridge16Record $Dir $Marker $raw
    $result=Get-Bridge16Diagnostic $Dir $Marker ''
    $result.Action='Rollback'
    $result.Changed=$true
    $result.RecoveryId=$BackupId
    $result.RecoveryAction=$note.action
    $result.RecoveryStep='reversed'
    if ($null -ne $note.next) {
        # These may be the only surviving copy of a candidate. Leave the pair inactive.
        Write-Information "Retained inactive candidate CodexMultiBridge16.$BackupId.*.pending" -InformationAction Continue
    }
    return $result
}

function Invoke-Cubase16Install {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('Check','Install','Update','Uninstall','Rollback')][string]$Action,
        [Parameter(Mandatory)][string]$Directory, [Parameter(Mandatory)][scriptblock]$Guard,
        [string]$BuildDir, [string]$SourceRoot, [string]$BackupId, [switch]$InstalledOnly
    )
    $ErrorActionPreference = 'Stop'
    if ($InstalledOnly -and ($Action -ne 'Check' -or $BackupId)) { throw 'Use -InstalledOnly with Check alone.' }
    if ($BackupId -and ($Action -notin @('Check','Rollback') -or $BackupId -cnotmatch '\A[0-9a-f]{32}\z')) {
        throw 'Use the 32-character backup ID returned by this installer with Check or Rollback.'
    }
    if ($Action -eq 'Rollback' -and -not $BackupId) { throw 'Rollback requires -BackupId.' }
    $dir = Resolve-Bridge16Folder $Directory
    $dll = Join-Path $dir 'CodexMultiBridge16.dll'
    $ticket = Join-Path $dir 'CodexMultiBridge16.private-install.json'
    $marker = Join-Path $dir 'CodexMultiBridge16.private-transition.json'
    if ($Action -eq 'Check' -and ($InstalledOnly -or $BackupId)) {
        return Get-Bridge16Diagnostic $dir $marker $BackupId
    }
    if (Test-Bridge16File $marker) {
        if ($Action -eq 'Rollback') {
            return Undo-Bridge16Transition $dir $marker $BackupId $Guard
        }
        throw 'Installation in progress or interrupted. Use Check -InstalledOnly after the installer stops.'
    }
    $current = Read-Bridge16Pair $dll $ticket
    $candidate = $null
    if ($BackupId) {
        $prefix = Join-Path $dir "CodexMultiBridge16.$BackupId"
        $candidate = Read-Bridge16Pair "$prefix.dll.disabled" "$prefix.json.disabled"
        if ($null -eq $candidate) { throw 'Backup ID not found.' }
    } elseif (-not $InstalledOnly -and $Action -ne 'Uninstall') {
        $candidate = Read-Bridge16Build $BuildDir $SourceRoot
    }
    $same = ($current -and $candidate -and $current.Build.dll_sha256 -ceq $candidate.Build.dll_sha256 -and
             $current.Build.manifest_sha256 -ceq $candidate.Build.manifest_sha256 -and
             $current.Build.build_id -ceq $candidate.Build.build_id)
    $report = [ordered]@{
        Action=$Action; Target=$dll; Host='16.0.5.174'; HostChecked=$false
        MailboxSuffix='hosts\c16_0_5_174'; Changed=$false; BackupId=$null
        PreviousBuild=$(if ($current) { $current.Build.build_id })
        CandidateBuild=$(if ($candidate) { $candidate.Build.build_id })
        CandidateSha256=$(if ($candidate) { $candidate.Build.dll_sha256 })
        InstalledBuild=$(if ($current) { $current.Build.build_id })
        InstalledSha256=$(if ($current) { $current.Build.dll_sha256 })
        MatchesBefore=[bool]$same
    }
    if ($Action -eq 'Check' -or $same) { return [pscustomobject]$report }
    if ($Action -eq 'Install' -and $current) { throw 'An owned 16 bridge is installed. Use Update to back it up and change it.' }
    if ($Action -in @('Update','Uninstall') -and -not $current) { throw 'No matching 16 installation.' }

    & $Guard
    $id = [guid]::NewGuid().ToString('N')
    $prefix = Join-Path $dir "CodexMultiBridge16.$id"
    $tempDll = "$prefix.dll.pending"
    $tempTicket = "$prefix.json.pending"
    $pending = @{}
    $moves = [Collections.Generic.List[object]]::new()
    $handle = $null
    $record = $null
    $staged = $null
    # An interruption can enter finally directly, skipping catch altogether.
    # Once a marker is held, only a verified terminal state permits cleanup.
    $started = $false
    $settled = $false
    try {
        if ($candidate) {
            $b = $candidate.Build
            $payload = [ordered]@{
                owner='cubase-mcp/source-install16/v1'; format=1; host='16.0.5.174'; branch='formal'
                variant=16; dll='CodexMultiBridge16.dll'; build_id=$b.build_id
                dll_sha256=$b.dll_sha256; manifest_sha256=$b.manifest_sha256
            }
            $bytes = Get-Bridge16Bytes $candidate.Path
            if ((Get-Bridge16Digest $bytes) -cne $b.dll_sha256) { throw 'Candidate changed while staging.' }
            $ticketBytes = [Text.Encoding]::UTF8.GetBytes(($payload | ConvertTo-Json -Compress))
            $ticketHash = Get-Bridge16Digest $ticketBytes
            Write-Bridge16Stage $tempDll $bytes
            $pending[$tempDll] = $b.dll_sha256
            Write-Bridge16Stage $tempTicket $ticketBytes
            $pending[$tempTicket] = $ticketHash
            $staged = Read-Bridge16Pair $tempDll $tempTicket
            if ($null -eq $staged -or $staged.TicketHash -cne $ticketHash) { throw 'Staging verification failed.' }
        }
        # No cross-version renames, no overwrites. Disable DLL first, publish DLL last.
        & $Guard
        if ((Resolve-Bridge16Folder $Directory) -cne $dir) { throw 'Component directory changed.' }
        $latest = Read-Bridge16Pair $dll $ticket
        if (([bool]$current -ne [bool]$latest) -or ($current -and $latest.TicketHash -cne $current.TicketHash)) {
            throw 'Installation changed during preparation.'
        }
        # Reserve this 16-only name and flush the record before the first rename.
        $record = New-Bridge16Record $id $Action $current $staged
        $handle = [IO.File]::Open($marker,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        $handle.Write($record,0,$record.Length)
        $handle.Flush($true)
        $note = Get-Bridge16Record $record
        if ((Get-Bridge16Plan $dir $note).Count -ne 0) { throw 'Initial layout changed.' }
        $started = $true
        Write-Information "16 bridge transition ID: $id" -InformationAction Continue
        if ($current) {
            Move-Bridge16File $dll "$prefix.dll.disabled" $current.Build.dll_sha256 $moves
            Move-Bridge16File $ticket "$prefix.json.disabled" $current.TicketHash $moves
            $report.BackupId = $id
        }
        if ($candidate) {
            Move-Bridge16File $tempTicket $ticket $ticketHash $moves
            Move-Bridge16File $tempDll $dll $b.dll_sha256 $moves
            $installed = Read-Bridge16Pair $dll $ticket
            if ($null -eq $installed -or $installed.TicketHash -cne $ticketHash) { throw 'Installation verification failed.' }
            $report.InstalledBuild = $installed.Build.build_id
            $report.InstalledSha256 = $installed.Build.dll_sha256
        } else {
            if ((Test-Bridge16File $dll) -or (Test-Bridge16File $ticket)) { throw 'Installation changed during removal.' }
            $report.InstalledBuild = $null
            $report.InstalledSha256 = $null
        }
        $final = Get-Bridge16Plan $dir $note
        if ($final.Count -ne $final.Steps.Count) { throw 'Final layout not verified.' }
        $report.Changed = $true
        $settled = $true
        return [pscustomobject]$report
    } catch {
        $failure = $_
        if ($null -ne $handle) {
            $settled = $false
            try {
                if (-not $started) { throw 'Initial transition record was not verified.' }
                Restore-Bridge16Prefix $dir $note $moves.Count $moves
                $settled = $true
            } catch {
                throw "Stopped recovery to avoid replacing changed files. Do not start Cubase. Retain $marker, $prefix.* and the active pair. Use Check -InstalledOnly. $($failure.Exception.Message) $($_.Exception.Message)"
            }
        }
        throw $failure
    } finally {
        if ($null -ne $handle) {
            $handle.Dispose()
            if ($settled) { Clear-Bridge16Record $dir $marker $record }
            else { $pending.Clear() } # Preserve every file for the next explicit check.
        }
        # Only remove private staging files created by this call and still identical.
        foreach ($tmp in $pending.Keys) {
            try {
                if ((Resolve-Bridge16Folder $Directory) -ceq $dir -and (Test-Bridge16File $tmp) -and
                    (Get-Bridge16Digest (Get-Bridge16Bytes $tmp)) -ceq $pending[$tmp]) { [IO.File]::Delete($tmp) }
            } catch { Write-Warning "Could not verify or remove the inactive staging file $tmp." }
        }
    }
}
