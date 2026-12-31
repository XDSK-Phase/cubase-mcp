# Cubase MCP 16. Local source build only. No download, elevation or host launch.
# Run from a reviewed source checkout. Only the 16-specific pair is managed.
[CmdletBinding()]
param(
    [ValidateSet('Check','Install','Update','Uninstall','Rollback')]
    [string]$Action = 'Check',
    [string]$BuildDir = (Join-Path $PSScriptRoot 'build'),
    [string]$BackupId,
    [switch]$InstalledOnly
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess -or $env:OS -ne 'Windows_NT') {
    throw 'Use Windows PowerShell 5.1 x64 or PowerShell 7 x64.'
}
. (Join-Path $PSScriptRoot 'install-core.ps1')

# CommonProgramFiles is a Windows known folder. No user-selectable installation root.
$common = [Environment]::GetFolderPath('CommonProgramFiles')
if (-not $common) { throw 'Windows could not locate Common Program Files.' }
$destination = Join-Path $common 'Steinberg\Shared Components'
$guard = {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    try {
        $principal = [Security.Principal.WindowsPrincipal]::new($identity)
        if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
            throw 'Review Check first. For changes, use a 64-bit PowerShell with administrator rights.'
        }
    } finally { $identity.Dispose() }
    if (Get-Process -ErrorAction Stop | Where-Object { Test-Bridge16HostName $_.ProcessName }) {
        throw 'Save your work and close Cubase and Nuendo before changing the shared component folder.'
    }
}
Invoke-Cubase16Install -Action $Action -BuildDir $BuildDir -BackupId $BackupId -InstalledOnly:$InstalledOnly `
    -SourceRoot (Join-Path $PSScriptRoot 'src') -Directory $destination -Guard $guard
