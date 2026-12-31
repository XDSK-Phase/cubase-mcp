# Pure fixtures. Run in a fresh local copy of native/. Never invoke install.ps1.
# No outside folders, processes, system settings or real DLLs.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$native = Split-Path -Parent $PSScriptRoot
foreach ($leaf in @('install.ps1','install-core.ps1')) {
    $t=$null; $e=$null
    $null = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $native $leaf),[ref]$t,[ref]$e)
    if ($e) { throw "$leaf syntax error: $($e[0].Message)" }
}
. (Join-Path $native 'install-core.ps1')
$root = Join-Path $PSScriptRoot ('fake16-'+[guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $root) { throw 'Use a fresh test folder.' }
$box=Join-Path $root 'fictional components'
$build=Join-Path $root 'build'
$src=Join-Path $root 'src'
$src16=Join-Path $src 'host16'
$header=Join-Path $src16 'host16_trial.hpp'
$manifestPath=Join-Path $build 'multi_bridge16.manifest.json'
$receipt=Join-Path $build 'build.json'
$sourceDll=Join-Path $build 'CodexMultiBridge16.dll'
$active=Join-Path $box 'CodexMultiBridge16.dll'
$ticket=Join-Path $box 'CodexMultiBridge16.private-install.json'
$one='1234567890abcdef'
$two='fedcba0987654321'
$headerText='constexpr bool kOn = false;'
$counts=[pscustomobject]@{Checks=0; Denied=0}
function Expect-16([bool]$Pass,[string]$What) {
    if (-not $Pass) { throw "Failed: $What" }
    $counts.Checks++
}
function Write-Fake16([string]$Path,[string]$Value) { [IO.File]::WriteAllBytes($Path,[Text.Encoding]::UTF8.GetBytes($Value)) }
function Set-Fake16Json([string]$Path,$Value) { Write-Fake16 $Path ($Value | ConvertTo-Json -Depth 5 -Compress) }
function Get-Fake16Hash([string]$Path) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
function New-Fake16Build([string]$Id,[string]$Text=$headerText) {
    Write-Fake16 $header $Text
    Write-Fake16 $sourceDll ('not executable. synthetic id '+$Id)
    Set-Fake16Json $manifestPath ([ordered]@{
        artifact='multi_bridge16.manifest';variant=16;dll='CodexMultiBridge16.dll'
        build_id=$Id;build_id15='0000000000000001';source_fingerprint=$Id
        inputs=@{'host16/host16_trial.hpp'=(Get-Fake16Hash $header).Substring(0,16)}
    })
    Set-Fake16Json $receipt ([ordered]@{
        format=1;host='16.0.5.174';branch='formal';variant=16;dll='CodexMultiBridge16.dll'
        build_id=$Id;dll_sha256=(Get-Fake16Hash $sourceDll); manifest_sha256=(Get-Fake16Hash $manifestPath)
    })
}
function Get-Fake16State {
    return (@(Get-ChildItem -LiteralPath $box -File -Force | Sort-Object Name | ForEach-Object {
        $_.Name+'='+(Get-Fake16Hash $_.FullName)
    }) -join '|')
}
function Invoke-Fake16([string]$Mode,[string]$Id,[scriptblock]$Guard={}) {
    return Invoke-Cubase16Install -Action $Mode -Directory $box -BuildDir $build -SourceRoot $src -Guard $Guard -BackupId $Id
}
function Refused-16([scriptblock]$Do,[string]$Why) {
    $before=Get-Fake16State
    $refused=$false
    try { $null=& $Do } catch {
        $refused=$true
        if ($_.Exception.Message -notmatch $Why) { throw }
    }
    Expect-16 $refused "expected refusal /$Why/"
    Expect-16 ((Get-Fake16State) -ceq $before) "unchanged fake shared folder /$Why/"
    $counts.Denied++
}


function New-Stopped16([string]$Action,[bool]$HadPrevious,[int]$Cut) {
    # Lay out a fresh artificial interrupted operation. No processes or locks are needed.
    $id = [guid]::NewGuid().ToString('N')
    $dir = Join-Path $root ('interrupted-'+$id)
    $null = [IO.Directory]::CreateDirectory($dir)
    $base = Join-Path $dir 'CodexMultiBridge16'
    $prefix = "$base.$id"
    $oldPair=$null; $nextPair=$null
    if ($HadPrevious) {
        Write-Bridge16Stage "$base.dll" $sampleA.Dll
        Write-Bridge16Stage "$base.private-install.json" $sampleA.Ticket
        $oldPair = Read-Bridge16Pair "$base.dll" "$base.private-install.json"
    }
    if ($Action -ne 'Uninstall') {
        Write-Bridge16Stage "$prefix.dll.pending" $sampleB.Dll
        Write-Bridge16Stage "$prefix.json.pending" $sampleB.Ticket
        $nextPair = Read-Bridge16Pair "$prefix.dll.pending" "$prefix.json.pending"
    }
    $marker="$base.private-transition.json"
    Write-Bridge16Stage $marker (New-Bridge16Record $id $Action $oldPair $nextPair)
    if ($HadPrevious) {
        if ($Cut -ge 1) { [IO.File]::Move("$base.dll","$prefix.dll.disabled") }
        if ($Cut -ge 2) { [IO.File]::Move("$base.private-install.json","$prefix.json.disabled") }
        $Cut-=2
    }
    if ($Action -ne 'Uninstall') {
        if ($Cut -ge 1) { [IO.File]::Move("$prefix.json.pending","$base.private-install.json") }
        if ($Cut -ge 2) { [IO.File]::Move("$prefix.dll.pending","$base.dll") }
    }
    Write-Fake16 (Join-Path $dir 'CodexMultiBridge.dll') 'retained 15'
    Write-Fake16 (Join-Path $dir 'CodexMultiBridge.private-install.json') 'retained ticket 15'
    return [pscustomobject]@{Dir=$dir; Id=$id; Base=$base; Prefix=$prefix; Marker=$marker}
}

function Inspect-Stopped16($Item) {
    return Invoke-Cubase16Install -Action Check -Directory $Item.Dir -InstalledOnly -Guard { throw 'Check cannot call Guard' }
}

function Check-Stopped16($Item) {
    return Invoke-Cubase16Install -Action Check -Directory $Item.Dir -BackupId $Item.Id -Guard { throw 'Check cannot call Guard' }
}

function Reverse-Stopped16($Item,[scriptblock]$Guard={}) {
    return Invoke-Cubase16Install -Action Rollback -Directory $Item.Dir -BackupId $Item.Id -Guard $Guard
}

function Assert-Stopped16Unchanged($Item,[scriptblock]$Do,[string]$Reason) {
    & {
        $box=$Item.Dir
        Refused-16 $Do $Reason
    }
}


function Test-InterruptedMove16 {
    # The build folder contains B. Each subcase starts with an independent installed A.
    $cases = @('replace_ticket','during_reverse','unrecorded_0','unrecorded_1','unrecorded_2','unrecorded_3',
               'wrong_move_path','wrong_move_hash','stop_pipeline')
    foreach ($mode in $cases) {
        $dir = Join-Path $root ('exception-'+$mode)
        $null=[IO.Directory]::CreateDirectory($dir)
        $base = Join-Path $dir 'CodexMultiBridge16'
        Write-Bridge16Stage "$base.dll" $sampleA.Dll
        Write-Bridge16Stage "$base.private-install.json" $sampleA.Ticket
        Write-Fake16 (Join-Path $dir 'CodexMultiBridge.dll') 'keep DLL 15'
        Write-Fake16 (Join-Path $dir 'CodexMultiBridge.private-install.json') 'keep ticket 15'
        $probe=[pscustomobject]@{Mode=$mode; Prefix=$null; Blocked=$false}
        & {
            $realMove=(Get-Command Move-Bridge16File -CommandType Function).ScriptBlock
            function Move-Bridge16File([string]$From,[string]$To,[string]$Hash,$Moves) {
                if ($null -ne $Moves) {
                    $n=$Moves.Count
                    if ($n -eq 0) {
                        $probe.Prefix=$To.Substring(0,$To.Length - '.dll.disabled'.Length)
                    }
                    if ($probe.Mode -eq 'replace_ticket' -and $n -eq 1) {
                        Write-Fake16 $From 'intervening receipt'
                    }
                    if ($probe.Mode -eq ('unrecorded_'+$n)) {
                        & $realMove $From $To $Hash $null
                        throw 'moved before recording the step'
                    }
                    if ($n -eq 1 -and $probe.Mode -eq 'wrong_move_path') {
                        $Moves[0].To+='-other'
                        throw 'incorrect move path'
                    }
                    if ($n -eq 1 -and $probe.Mode -eq 'wrong_move_hash') {
                        $Moves[0].Hash='f'*64
                        throw 'incorrect move hash'
                    }
                    if ($probe.Mode -eq 'during_reverse' -and $n -eq 2) { throw 'begin undo' }
                    & $realMove $From $To $Hash $Moves
                    if ($probe.Mode -eq 'stop_pipeline' -and $n -eq 0) {
                        # Select-Object -First ends the upstream pipeline, exercising finally without catch.
                        Write-Output 'stop after first move'
                        throw 'pipeline did not stop'
                    }
                } else {
                    & $realMove $From $To $Hash $null
                    if ($probe.Mode -eq 'during_reverse') {
                        Write-Fake16 ($probe.Prefix+'.dll.pending') 'changed candidate'
                    }
                }
            }
            $opts=@{Action='Update';Directory=$dir;BuildDir=$build;SourceRoot=$src;Guard={}}
            if ($probe.Mode -eq 'stop_pipeline') {
                $stopped=Invoke-Cubase16Install @opts | Select-Object -First 1
                $probe.Blocked=($stopped -ceq 'stop after first move')
            } else {
                try { $null=Invoke-Cubase16Install @opts } catch {
                    if ($_.Exception.Message -notmatch 'Stopped recovery') { throw }
                    $probe.Blocked=$true
                }
            }
        }
        $marker="$base.private-transition.json"
        Expect-16 ($probe.Blocked -and [IO.File]::Exists($marker)) "$mode kept transition"
        $diag=Invoke-Cubase16Install -Action Check -Directory $dir -InstalledOnly -Guard { throw 'read only' }
        $prefix="$base.$($diag.RecoveryId)"
        Expect-16 ($diag.RecoveryId -and $prefix -ceq $probe.Prefix -and
                   -not $diag.CanInstall -and -not $diag.CanRestore) "$mode recorded id"
        $count = if ($mode -like 'unrecorded_*') { 1+[int]$mode.Substring(11) } else { 1 }
        $expected=@{}
        $expected["$prefix.dll.disabled"]=Get-Bridge16Digest $sampleA.Dll
        $ticketA=if ($count -eq 1) { "$base.private-install.json" } else { "$prefix.json.disabled" }
        $ticketB=if ($count -lt 3) { "$prefix.json.pending" } else { "$base.private-install.json" }
        $dllB=if ($count -lt 4) { "$prefix.dll.pending" } else { "$base.dll" }
        $expected[$ticketA]=Get-Bridge16Digest $sampleA.Ticket
        $expected[$ticketB]=Get-Bridge16Digest $sampleB.Ticket
        $expected[$dllB]=Get-Bridge16Digest $sampleB.Dll
        if ($mode -eq 'replace_ticket') {
            $expected[$ticketA]=Get-Bridge16Digest ([Text.Encoding]::UTF8.GetBytes('intervening receipt'))
        }
        if ($mode -eq 'during_reverse') {
            $expected[$dllB]=Get-Bridge16Digest ([Text.Encoding]::UTF8.GetBytes('changed candidate'))
        }
        foreach ($slot in @("$base.dll","$base.private-install.json","$prefix.dll.disabled",
                            "$prefix.json.disabled","$prefix.dll.pending","$prefix.json.pending")) {
            Expect-16 ([IO.File]::Exists($slot) -eq $expected.ContainsKey($slot)) "$mode layout $slot"
            if ($expected.ContainsKey($slot)) {
                Expect-16 ((Get-Fake16Hash $slot) -ceq $expected[$slot]) "$mode bytes $slot"
            }
        }
        $note=Get-Bridge16Record (Get-Bridge16Bytes $marker)
        Expect-16 ($note.action -eq 'Update' -and $note.id -ceq $diag.RecoveryId -and
                   $note.old.dll -ceq (Get-Bridge16Digest $sampleA.Dll) -and
                   $note.old.ticket -ceq (Get-Bridge16Digest $sampleA.Ticket) -and
                   $note.next.dll -ceq (Get-Bridge16Digest $sampleB.Dll) -and
                   $note.next.ticket -ceq (Get-Bridge16Digest $sampleB.Ticket)) "$mode original record"
        $item=[pscustomobject]@{Dir=$dir;Id=$diag.RecoveryId}
        if ($mode -in @('replace_ticket','during_reverse')) {
            Expect-16 ($diag.RecoveryIssue -and -not $diag.CanRecover) "$mode cannot recover"
            Assert-Stopped16Unchanged $item { Reverse-Stopped16 $item } 'changed|unmanaged'
        } else {
            $steps=@('old_dll_disabled','old_pair_disabled','new_ticket_only','new_pair_active')
            Expect-16 ($diag.CanRecover -and $diag.RecoveryStep -ceq $steps[$count-1]) "$mode explicit recovery only"
            Expect-16 ((Reverse-Stopped16 $item).InstalledBuild -ceq $one) "$mode explicit restoration"
        }
        Expect-16 ([IO.File]::ReadAllText((Join-Path $dir 'CodexMultiBridge.dll')) -ceq 'keep DLL 15' -and
                   [IO.File]::ReadAllText((Join-Path $dir 'CodexMultiBridge.private-install.json')) -ceq 'keep ticket 15') "$mode 15 unchanged"
    }

    foreach ($damaged in @('','{"owner":')) {
        $item=New-Stopped16 'Update' $true 1
        Write-Fake16 $item.Marker $damaged
        $diag=Inspect-Stopped16 $item
        Expect-16 ($diag.RecoveryIssue -and -not $diag.CanRecover -and -not $diag.CanInstall -and
                   -not $diag.RecoveryId) 'damaged marker must be kept'
        Assert-Stopped16Unchanged $item { Reverse-Stopped16 $item } '.+'
    }
}

function Test-Reentry16 {
    foreach ($scenario in @(
        @('Install',$false,2),@('Update',$true,4),@('Uninstall',$true,2),
        @('Rollback',$true,4),@('Rollback',$false,2)
    )) {
        $kind = $scenario[0]; $had = $scenario[1]
        for ($cut=0; $cut -le $scenario[2]; $cut++) {
            $item = New-Stopped16 $kind $had $cut
            $diag = Inspect-Stopped16 $item
            $plan = Check-Stopped16 $item
            Expect-16 ($diag.CanRecover -and $plan.CanRecover -and $diag.RecoveryId -ceq $item.Id -and
                       -not $diag.CanInstall -and -not $plan.CanRestore) "$kind cut $cut inspection"
            if ($had -and $cut -eq 1) {
                Expect-16 ($diag.RecoveryStep -eq 'old_dll_disabled' -and $diag.Active.ReceiptRecognized -and
                           -not $diag.Active.Verified -and -not $diag.Active.DllPresent -and
                           $plan.Backup.DllPresent -and -not $plan.Backup.ReceiptPresent) 'old ticket and moved DLL'
            }
            if ($had -and $cut -ge 2) {
                Expect-16 ($plan.Backup.Verified -and $plan.CandidateBuild -ceq $one) 'separate complete backup'
            }
            if (($had -and $cut -eq 3) -or (-not $had -and $cut -eq 1)) {
                Expect-16 ($diag.RecoveryStep -eq 'new_ticket_only' -and $diag.Active.ReceiptRecognized -and
                           -not $diag.Active.DllPresent -and $null -eq $diag.InstalledBuild) 'new ticket alone'
            }
            Assert-Stopped16Unchanged $item {
                Invoke-Cubase16Install -Action Rollback -Directory $item.Dir -BackupId ('0'*32) -Guard {}
            } 'not the interrupted operation'
            Assert-Stopped16Unchanged $item {Reverse-Stopped16 $item {throw 'occupied'}} 'occupied'
            $finished=Reverse-Stopped16 $item
            Expect-16 ($finished.Changed -and $finished.RecoveryStep -eq 'reversed' -and
                       -not [IO.File]::Exists($item.Marker)) 'marker cleared after re-entry'
            if ($had) {
                Expect-16 ($finished.InstalledBuild -ceq $one -and
                           $finished.InstalledSha256 -ceq (Get-Bridge16Digest $sampleA.Dll)) 'restore original bytes'
            } else {
                Expect-16 (-not $finished.Active.DllPresent -and -not $finished.Active.ReceiptPresent) 'undo first install'
            }
            if ($kind -ne 'Uninstall') {
                $retained = Read-Bridge16Pair ($item.Prefix+'.dll.pending') ($item.Prefix+'.json.pending')
                Expect-16 ($retained.Build.build_id -ceq $two) 'candidate stays disabled'
            }
            Expect-16 ([IO.File]::ReadAllText((Join-Path $item.Dir 'CodexMultiBridge.dll')) -ceq 'retained 15' -and
                       [IO.File]::ReadAllText((Join-Path $item.Dir 'CodexMultiBridge.private-install.json')) -ceq 'retained ticket 15') 'neighbor pair retained'
        }
    }

    $item = New-Stopped16 'Update' $true 3
    Write-Fake16 ($item.Base+'.dll') 'another owner'
    $diag = Check-Stopped16 $item
    Expect-16 (-not $diag.CanRecover -and $diag.Backup.Verified -and -not $diag.CanRestore -and
               -not $diag.CanInstall) 'unexpected active content blocks recovery'
    Assert-Stopped16Unchanged $item {Reverse-Stopped16 $item} 'conflict'

    $item = New-Stopped16 'Update' $true 3
    Write-Fake16 ($item.Prefix+'.dll.pending') 'another owner'
    $diag = Check-Stopped16 $item
    Expect-16 (-not $diag.CanRecover -and $diag.Backup.Verified) 'changed staged bytes'
    Assert-Stopped16Unchanged $item {Reverse-Stopped16 $item} 'changed'
    $item = New-Stopped16 'Update' $true 1
    [IO.File]::Delete($item.Marker)
    Expect-16 (-not (Inspect-Stopped16 $item).CanRecover) 'no transaction evidence'
    Assert-Stopped16Unchanged $item {Reverse-Stopped16 $item} 'unmanaged'

    $item = New-Stopped16 'Update' $true 3
    $record=Read-Bridge16Object (Get-Bridge16Bytes $item.Marker)
    $record.old.ticket=('a'*64)
    Set-Fake16Json $item.Marker $record
    Expect-16 (-not (Inspect-Stopped16 $item).CanRecover) 'record differs from actual pair'
    Assert-Stopped16Unchanged $item {Reverse-Stopped16 $item} 'no longer match'

    $item = New-Stopped16 'Update' $true 3
    & {
        $realMove=(Get-Command Move-Bridge16File -CommandType Function).ScriptBlock
        $stop=[pscustomobject]@{N=0}
        function Move-Bridge16File([string]$From,[string]$To,[string]$Hash,$Moves) {
            $stop.N++
            if ($stop.N -eq 2) { throw 'recovery interruption' }
            & $realMove $From $To $Hash $Moves
        }
        try { $null=Reverse-Stopped16 $item; throw 'not interrupted' } catch {
            if ($_.Exception.Message -notmatch 'recovery interruption') { throw }
        }
    }
    Expect-16 ((Inspect-Stopped16 $item).RecoveryStep -eq 'old_pair_disabled') 'interruption of explicit rollback'
    Expect-16 ((Reverse-Stopped16 $item).InstalledBuild -ceq $one) 'second explicit rollback can finish'
}

try {
    foreach ($name in @('Cubase 16','Cubase15','Cubase','Nuendo 15','Nuendo14','cubase 16.0','Nuendo')) {
        Expect-16 (Test-Bridge16HostName $name) "running DAW $name"
    }
    foreach ($name in @('CubaseHelper','NuendoPluginScanner','Cubase 16 Helper','OtherCubase','Cubase.exe','')) {
        Expect-16 (-not (Test-Bridge16HostName $name)) "unrelated process $name"
    }
    foreach ($d in @($box,$build,$src16)) { $null=[IO.Directory]::CreateDirectory($d) }
    $neighbors=@('CodexMultiBridge.dll','CodexMultiBridge.private-install.json','other.txt','CodexMultiBridge16.previous.disabled')
    foreach ($n in $neighbors) { Write-Fake16 (Join-Path $box $n) ('unchanged '+$n) }
    New-Fake16Build $one
    $initial = Get-Fake16State
    $ready = Invoke-Fake16 Check '' {throw 'no host or privilege checks for Check'}
    Expect-16 (-not $ready.Changed -and $ready.CandidateBuild -ceq $one -and -not $ready.InstalledBuild -and
               -not $ready.HostChecked -and (Get-Fake16State) -ceq $initial) 'read only preview'
    Refused-16 {Invoke-Fake16 Install '' {throw 'no permission'}} 'no permission'
    Refused-16 {Invoke-Fake16 Update} 'No matching'
    Refused-16 {Invoke-Fake16 Rollback} 'requires'
    Refused-16 {Invoke-Fake16 Rollback '..\other'} '32-character'
    Refused-16 {Invoke-Fake16 Rollback ('a'*32)} 'not found'
    Expect-16 (-not (Invoke-Fake16 Check ('a'*32)).CanRestore) 'unknown backup reported'
    foreach ($tuple in @(@('host','15.0.30.287'),@('branch','trial'),@('variant',15),@('variant','16'),@('trial',$true),
                          @('format',2),@('dll','CodexMultiBridge.dll'),@('build_id',$two),@('manifest_sha256',('f'*64)),
                          @('dll_sha256',('a'*64)))) {
        New-Fake16Build $one
        $b=Read-Bridge16Object (Get-Bridge16Bytes $receipt)
        Add-Member -InputObject $b -NotePropertyName $tuple[0] -NotePropertyValue $tuple[1] -Force
        Set-Fake16Json $receipt $b
        Refused-16 {Invoke-Fake16 Install} 'build|variant|trial|digest|integer'
    }
    foreach ($tuple in @(@('variant','16'),@('variant',15),@('build_id15',$one),@('source_fingerprint',$two),
                          @('artifact','multi_bridge.manifest'),@('dll','CodexMultiBridge.dll'))) {
        New-Fake16Build $one
        $m=Read-Bridge16Object (Get-Bridge16Bytes $manifestPath)
        $key=$tuple[0];$m.$key=$tuple[1]
        Set-Fake16Json $manifestPath $m
        $b=Read-Bridge16Object (Get-Bridge16Bytes $receipt)
        $b.manifest_sha256=Get-Fake16Hash $manifestPath
        Set-Fake16Json $receipt $b
        Refused-16 {Invoke-Fake16 Install} 'variant 16'
    }
    New-Fake16Build $one 'constexpr bool kOn = true;'
    Refused-16 {Invoke-Fake16 Install} 'formal host16_trial'
    New-Fake16Build $one
    Write-Fake16 $header ('//changed '+$headerText)
    Refused-16 {Invoke-Fake16 Install} 'formal host16_trial'
    New-Fake16Build $one
    Write-Fake16 $sourceDll 'bogus'
    $b=Read-Bridge16Object (Get-Bridge16Bytes $receipt)
    $b.dll_sha256=Get-Fake16Hash $sourceDll
    Set-Fake16Json $receipt $b
    Refused-16 {Invoke-Fake16 Install} 'embedded build ID'
    New-Fake16Build $one
    Write-Fake16 $active 'unmanaged previous version'
    Refused-16 {Invoke-Fake16 Install} 'unmanaged'
    $unmanaged = Invoke-Cubase16Install -Directory $box -Action Check -InstalledOnly -Guard {throw 'not called'}
    Expect-16 (-not $unmanaged.CanInstall -and -not $unmanaged.CanRecover -and $unmanaged.Active.DllPresent -and
               -not $unmanaged.Active.ReceiptPresent) 'unknown directory remains unchanged'
    Write-Fake16 $ticket '{"owner":"elsewhere"}'
    Refused-16 {Invoke-Fake16 Update} 'unmanaged'
    Refused-16 {Invoke-Fake16 Uninstall} 'unmanaged'
    [IO.File]::Delete($active)
    Refused-16 {Invoke-Fake16 Install} 'unmanaged'
    [IO.File]::Delete($ticket)
    $first=Invoke-Fake16 Install
    Expect-16 ($first.Changed -and $first.InstalledBuild -ceq $one -and -not $first.BackupId -and
               (Get-Fake16Hash $active) -ceq (Get-Fake16Hash $sourceDll)) 'installation'
    $unchanged=Get-Fake16State
    Expect-16 (-not (Invoke-Fake16 Install).Changed -and (Get-Fake16State) -ceq $unchanged) 'idempotent install'
    $sampleA=@{Dll=[IO.File]::ReadAllBytes($active);Ticket=[IO.File]::ReadAllBytes($ticket)}
    $badTicket = Read-Bridge16Object $sampleA.Ticket
    $badTicket.build_id = $two
    Set-Fake16Json $ticket $badTicket
    $mislabel=Invoke-Cubase16Install -Directory $box -Action Check -InstalledOnly -Guard {throw 'not called'}
    Expect-16 (-not $mislabel.Active.Verified -and $null -eq $mislabel.InstalledBuild) 'wrong active build ID not promoted'
    Refused-16 {Invoke-Fake16 Uninstall} 'embedded build ID'
    [IO.File]::WriteAllBytes($ticket,$sampleA.Ticket)
    $valid=[IO.File]::ReadAllBytes($active)
    Write-Fake16 $active 'unexpected replacement'
    Refused-16 {Invoke-Fake16 Uninstall} 'changed'
    [IO.File]::WriteAllBytes($active,$valid)
    New-Fake16Build $two
    Refused-16 {Invoke-Fake16 Install} 'Update'
    $gate=[pscustomobject]@{N=0}
    Refused-16 {Invoke-Fake16 Update '' {
        $gate.N++
        $name=if ($gate.N -eq 2) {'Cubase 16'} else {'CubaseHelper'}
        if (Test-Bridge16HostName $name) { throw 'new host' }
    }} 'new host'

    # Simulate a failure before each activation / deactivation move inside a child scope.
    foreach ($cut in 0..3) {
        & {
            $realMove = (Get-Command Move-Bridge16File -CommandType Function).ScriptBlock
            function Move-Bridge16File([string]$From,[string]$To,[string]$Hash,$Moves) {
                if ($null -ne $Moves -and $Moves.Count -eq $cut) { throw 'simulated move failure' }
                & $realMove $From $To $Hash $Moves
            }
            Refused-16 {Invoke-Fake16 Update} 'simulated move failure'
        }
    }
    $second=Invoke-Fake16 Update
    $sampleB=@{Dll=[IO.File]::ReadAllBytes($active);Ticket=[IO.File]::ReadAllBytes($ticket)}
    Test-InterruptedMove16
    $backup=$second.BackupId
    Expect-16 ($second.Changed -and $second.PreviousBuild -ceq $one -and $second.InstalledBuild -ceq $two -and
               $backup -cmatch '\A[a-f0-9]{32}\z') 'switch with backup'
    $old=Join-Path $box "CodexMultiBridge16.$backup.dll.disabled"
    Expect-16 ((Get-Fake16Hash $old) -ceq $first.InstalledSha256 -and
               (Invoke-Fake16 Check $backup).CandidateBuild -ceq $one) 'retained bytes'
    $oldTicket=Join-Path $box "CodexMultiBridge16.$backup.json.disabled"
    Set-Fake16Json $oldTicket $badTicket
    $mislabel=Invoke-Fake16 Check $backup
    Expect-16 (-not $mislabel.CanRestore -and -not $mislabel.Backup.Verified -and
               $null -eq $mislabel.CandidateBuild) 'wrong backup ID not promoted'
    Refused-16 {Invoke-Fake16 Rollback $backup} 'embedded build ID'
    [IO.File]::WriteAllBytes($oldTicket,$sampleA.Ticket)
    Write-Fake16 $old 'changed backup'
    Refused-16 {Invoke-Fake16 Rollback $backup} 'changed'
    [IO.File]::WriteAllBytes($old,$valid)
    [IO.File]::Delete($receipt)
    [IO.File]::Delete($sourceDll)
    $prior=Invoke-Fake16 Rollback $backup
    Expect-16 ($prior.Changed -and $prior.InstalledBuild -ceq $one -and $prior.BackupId -and
               (Get-Fake16Hash $old) -ceq $first.InstalledSha256) 'restore without a build, preserving both versions'
    $removed=Invoke-Fake16 Uninstall
    Expect-16 ($removed.Changed -and $removed.BackupId -and -not $removed.InstalledBuild -and
               -not [IO.File]::Exists($active) -and -not [IO.File]::Exists($ticket)) 'uninstall retains pair'
    Expect-16 ((Invoke-Fake16 Rollback $removed.BackupId).InstalledBuild -ceq $one) 'restore after uninstall'
    Expect-16 ((Invoke-Cubase16Install -Directory $box -Action Check -InstalledOnly -Guard {throw 'not called'}).InstalledBuild -ceq $one) 'status without build'
    Test-Reentry16
    # A new file at an old name wins. A failed recovery must not overwrite it.
    & {
        $realMove = (Get-Command Move-Bridge16File -CommandType Function).ScriptBlock
        $conflict = [pscustomobject]@{Backup=$null; Stopped=$false}
        function Move-Bridge16File([string]$From,[string]$To,[string]$Hash,$Moves) {
            if ($null -ne $Moves -and $Moves.Count -eq 1) {
                $conflict.Backup=$Moves[0].To
                Write-Fake16 $active 'another owner'
                throw 'intervening change'
            }
            & $realMove $From $To $Hash $Moves
        }
        try { $null=Invoke-Fake16 Uninstall } catch {
            if ($_.Exception.Message -notmatch 'Stopped recovery') { throw }
            $conflict.Stopped=$true
        }
        Expect-16 ($conflict.Stopped -and [IO.File]::ReadAllText($active) -ceq 'another owner' -and
                   (Get-Fake16Hash $conflict.Backup) -ceq $first.InstalledSha256) 'stop and retain both files'
    }
    foreach ($n in $neighbors) {
        Expect-16 ([IO.File]::ReadAllText((Join-Path $box $n)) -ceq ('unchanged '+$n)) 'unrelated bytes'
    }
    Expect-16 (@(Get-ChildItem -LiteralPath $box -File -Filter '*.pending').Count -eq 0) 'no staging remains'
    [pscustomobject]@{ SyntheticOnly=$true; Checks=$counts.Checks; RejectedUnchanged=$counts.Denied }
} finally {
    $top = [IO.Path]::GetFullPath($root)
    if ([IO.Path]::GetDirectoryName($top) -ceq [IO.Path]::GetFullPath($PSScriptRoot) -and
        [IO.Path]::GetFileName($top) -cmatch '\Afake16-[a-f0-9]{32}\z' -and
        [IO.Directory]::Exists($top) -and (Resolve-Bridge16Folder $top) -ceq $top) {
        Remove-Item -LiteralPath $top -Force -Recurse
    }
}
