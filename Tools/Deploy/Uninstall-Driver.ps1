<#
.SYNOPSIS
    卸载 SudoNative 内核驱动的快捷入口（等价于 Install-Driver.ps1 -Uninstall）。
.EXAMPLE
    .\Uninstall-Driver.ps1
    .\Uninstall-Driver.ps1 -AppDir 'D:\SudoNative\build\bin\Release' -RemoveFiles
#>
[CmdletBinding()]
param(
    [string] $AppDir = (Join-Path $env:ProgramFiles 'SudoNative'),
    [string] $ServiceName = 'SudoNativeCore',
    [switch] $RemoveFiles
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$installScript = Join-Path $PSScriptRoot 'Install-Driver.ps1'
if (-not (Test-Path -LiteralPath $installScript)) {
    Write-Host ('找不到 Install-Driver.ps1：' + $installScript) -ForegroundColor Red
    exit 2
}

$forward = @{ Uninstall = $true; AppDir = $AppDir; ServiceName = $ServiceName }
if ($RemoveFiles) { $forward['RemoveFiles'] = $true }
& $installScript @forward
exit $LASTEXITCODE
