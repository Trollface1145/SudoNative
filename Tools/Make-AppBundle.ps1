<#
.SYNOPSIS
    把 SudoNative 打成一个"拷进虚拟机就能双击运行"的包（含 Qt 运行库、VC 运行库、驱动）。

.DESCRIPTION
    虚拟机里报 MSVCP140.dll / Qt6Core.dll 找不到，是因为只拷了 exe。这个脚本把运行期依赖全部放到
    exe 旁边（app-local，不需要装 VC++ 运行时），再连驱动和安装脚本一起压成一个 zip。

    包名直接取 exe 的 PE 产品版本（CMake 生成的版本标识），例如：
      SudoNative-V0.3.8-Build22-270102-Assessment-win64.zip

    带 -Portable 时不附带任何环境库（Qt / VC 运行库），对应版本标识里的 _Portable 后缀；
    这种包只能跑在装好 Qt 6.8.3 + VC++ x64 运行时的机器上。

.PARAMETER SourceDir
    已构建的输出目录，默认 build\bin\Release。

.PARAMETER OutputDir
    zip 输出目录，默认 <仓库>\deploy。

.PARAMETER Portable
    打"无环境库"的版本：不拷 Qt dll / 插件目录 / CRT。

.EXAMPLE
    .\Tools\Make-AppBundle.ps1

.EXAMPLE
    .\Tools\Make-AppBundle.ps1 -Portable
#>
[CmdletBinding()]
param(
    [string] $SourceDir,
    [string] $OutputDir,
    [switch] $Portable
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $SourceDir) { $SourceDir = Join-Path $repoRoot 'build\bin\Release' }
if (-not $OutputDir) { $OutputDir = Join-Path $repoRoot 'deploy' }

function Write-Ok { param([string] $T) Write-Host ('  OK   ' + $T) -ForegroundColor Green }
function Write-Note { param([string] $T) Write-Host ('  注意 ' + $T) -ForegroundColor Yellow }
function Write-Bad { param([string] $T) Write-Host ('  失败 ' + $T) -ForegroundColor Red }

$exe = Join-Path $SourceDir 'SudoNative.exe'
if (-not (Test-Path -LiteralPath $exe)) {
    Write-Bad ('找不到 ' + $exe + '，先构建 Release')
    exit 2
}

$versionDisplay = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
if ([string]::IsNullOrWhiteSpace($versionDisplay)) {
    Write-Bad 'exe 里读不到 ProductVersion（版本资源没编进去？）'
    exit 3
}

Write-Host ''
Write-Host ('应用包：' + $versionDisplay) -ForegroundColor Cyan

if ($Portable) {
    if ($versionDisplay -notmatch '_Portable$') {
        Write-Note '当前 exe 不是 _Portable 构建，包仍按无环境库方式打（建议 -DSN_PORTABLE=ON 重编）'
    }
} elseif ($versionDisplay -match '_Portable$') {
    Write-Note '当前 exe 是 _Portable 构建，但这次按"自带运行库"打包；两者对不上，请确认'
}

$stage = Join-Path $OutputDir ('app_stage_' + ($versionDisplay -replace '[^0-9A-Za-z._-]', '_'))
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

# ---------------------------------------------------------------- 程序本体
Write-Host '[1/4] 拷贝程序本体'
if ($Portable) {
    # 无环境库版本：只放 exe 和子进程，Qt / CRT 靠目标机自己装
    foreach ($name in 'SudoNative.exe', 'SnFaultChild.exe') {
        $p = Join-Path $SourceDir $name
        if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination $stage -Force }
    }
    Write-Ok '只带 exe（需要目标机已装 Qt 6.8.3 + VC++ x64 运行时）'
} else {
    # 自带运行库版本：exe、Qt dll、插件目录全拷；安装器和冒烟测试程序不需要
    $skipFiles = @('SnUiSmoke.exe', 'vc_redist.x64.exe')
    Get-ChildItem -LiteralPath $SourceDir | Where-Object {
        $_.PSIsContainer -or ($skipFiles -notcontains $_.Name)
    } | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $stage -Recurse -Force
    }
    Write-Ok '程序 + Qt6 dll + 插件目录已就位'
}

# ---------------------------------------------------------------- VC 运行库
if (-not $Portable) {
    Write-Host '[2/4] 补 app-local VC 运行库'
    # 只拷了 exe 的虚拟机就卡在这里：MSVCP140.dll 缺失。把它和 vcruntime 放到 exe 旁边，
    # 目标机不用装 VC++ 运行时也能跑。
    $crtNames = @('msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll', 'vcruntime140.dll',
                  'vcruntime140_1.dll', 'concrt140.dll')
    $sys32 = Join-Path $env:SystemRoot 'System32'
    $copied = 0
    foreach ($name in $crtNames) {
        $from = Join-Path $sys32 $name
        if (Test-Path -LiteralPath $from) {
            Copy-Item -LiteralPath $from -Destination (Join-Path $stage $name) -Force
            $copied++
        }
    }
    if ($copied -ge 4) { Write-Ok ('CRT 已随包附带 ' + $copied + ' 个文件（无需安装 VC++ 运行时）') }
    else { Write-Note ('只找到 ' + $copied + ' 个 CRT 文件，目标机可能需要另装 vc_redist.x64.exe') }
} else {
    Write-Host '[2/4] 跳过 VC 运行库（_Portable）'
}

# ---------------------------------------------------------------- 驱动 + 脚本
Write-Host '[3/4] 放进驱动与安装脚本'
$kernelDir = Join-Path $stage 'kernel'
if (-not (Test-Path -LiteralPath $kernelDir)) { New-Item -ItemType Directory -Path $kernelDir -Force | Out-Null }
$sysSigned = Join-Path $SourceDir 'kernel\SudoNativeCore.sys'
if (Test-Path -LiteralPath $sysSigned) {
    $sig = Get-AuthenticodeSignature -LiteralPath $sysSigned
    if ($sig.Status -ne 'Valid') {
        Write-Bad ('kernel\SudoNativeCore.sys 签名无效（' + $sig.Status + '）：先跑 Tools\Sign-Driver.ps1')
        exit 577
    }
    Copy-Item -LiteralPath $sysSigned -Destination (Join-Path $kernelDir 'SudoNativeCore.sys') -Force
    # 程序目录的 kernel\ 里可能还躺着别的实验驱动，只发本项目的这一个
    Get-ChildItem -LiteralPath $kernelDir -Filter *.sys | Where-Object { $_.Name -ne 'SudoNativeCore.sys' } |
        Remove-Item -Force
    Write-Ok '已签名驱动 kernel\SudoNativeCore.sys'
} else {
    Write-Note '程序目录里没有 kernel\SudoNativeCore.sys，包内将不含驱动'
}

$cert = Join-Path $repoRoot '.certs\SudoNativeTestSigning.cer'
if (Test-Path -LiteralPath $cert) { Copy-Item -LiteralPath $cert -Destination (Join-Path $stage 'SudoNativeTestSigning.cer') -Force }
foreach ($script in 'Install-Driver.ps1', 'Uninstall-Driver.ps1') {
    $src = Join-Path $PSScriptRoot ('Deploy\' + $script)
    if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination (Join-Path $stage $script) -Force }
}

$runtimeNote = if ($Portable) {
    '本包是无环境库版本（_Portable）：目标机必须已安装 Qt 6.8.3 (msvc2022_64) 与 VC++ 2015-2022 x64 运行时，'
} else {
    '本包已带齐运行期依赖（Qt6 dll、插件、VC 运行库 app-local），不需要装别的东西。'
}
$readme = @"
SudoNative $versionDisplay
$runtimeNote

一、先跑起来（不需要管理员）
   双击 SudoNative.exe。
   如果启动时提示缺少 dll，说明拷贝时漏了文件：整个目录一起拷，不要只拷 exe。

二、加载内核组件（管理员 PowerShell，在本目录）
   powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly
   powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "$($stage)" -Start

   注意：目标机必须已开启测试签名模式（bcdedit /set testsigning on + 重启 + 桌面右下角"测试模式"水印），
   否则内核会以 577 拒绝加载。

三、验收（本次发布重点）
   1) 打开"行星齿轮变速箱"：不应蓝屏；本机没有 HWP 时应显示"本机 CPU 无 HWP（不读取）"。
   2) "影子对比"内核视图：要么有数据，要么明说不可用，不会伪造。
   3) 事件查看器 -> 系统：不应有新的 BugCheck(1001) / Kernel-Power 41。

四、卸载
   powershell -ExecutionPolicy Bypass -File .\Uninstall-Driver.ps1 -AppDir "$($stage)" -RemoveFiles
"@
Set-Content -LiteralPath (Join-Path $stage 'README.txt') -Value $readme -Encoding UTF8

# ---------------------------------------------------------------- 压缩
Write-Host '[4/4] 压缩'
if (-not (Test-Path -LiteralPath $OutputDir)) { New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null }
$zipName = 'SudoNative-' + ($versionDisplay -replace ' ', '-') + '-win64.zip'
$zipPath = Join-Path $OutputDir $zipName
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }

Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [System.IO.Compression.ZipFile]::Open($zipPath, 'Create')
try {
    foreach ($file in (Get-ChildItem -LiteralPath $stage -File | Sort-Object Name)) {
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive, $file.FullName, $file.Name, [System.IO.Compression.CompressionLevel]::Optimal)
    }
    foreach ($dir in (Get-ChildItem -LiteralPath $stage -Directory | Sort-Object Name)) {
        foreach ($file in (Get-ChildItem -LiteralPath $dir.FullName -File -Recurse)) {
            $rel = $file.FullName.Substring($stage.Length).TrimStart('\')
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive, $file.FullName, $rel, [System.IO.Compression.CompressionLevel]::Optimal)
        }
    }
} finally { $archive.Dispose() }

$hash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$size = (Get-Item -LiteralPath $zipPath).Length
Set-Content -LiteralPath ($zipPath + '.sha256') -Value ($hash + '  ' + $zipName) -Encoding ASCII
Write-Ok ($zipName + '（' + [math]::Round($size / 1MB, 1) + ' MB）')
Write-Host ('      sha256 ' + $hash)

Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue

Write-Host ''
Write-Host ('BUNDLE_RESULT=OK  ' + $zipPath) -ForegroundColor Green
exit 0
