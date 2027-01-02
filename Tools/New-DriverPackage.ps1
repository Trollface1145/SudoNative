<#
.SYNOPSIS
    把已签名的驱动 + 证书 + 安装脚本打成一个可直接拷到目标机的部署包（默认 deploy\driver）。

.DESCRIPTION
    只做"打包"，不改任何源码、不加载驱动。会先复核驱动签名，未签名直接拒绝打包，
    避免出现"包里的 sys 没签、目标机装上报 577"的情况。

    包内容：
      SudoNativeCore.sys          已测试签名的驱动
      SudoNativeTestSigning.cer   公钥证书（目标机导入信任用）
      Install-Driver.ps1          目标机安装脚本
      Uninstall-Driver.ps1        目标机卸载脚本
      README.txt                  三步操作说明与错误码对照
      package-manifest.txt        哈希、证书指纹、生成时间

.PARAMETER SysPath
    已签名的驱动，默认 build\kernel\SudoNativeCore.sys。

.PARAMETER CertPath
    公钥证书，默认 .certs\SudoNativeTestSigning.cer（由 Sign-Driver.ps1 生成）。

.PARAMETER OutputDir
    输出目录，默认 <仓库>\deploy\driver（该目录已被 .gitignore 忽略）。

.EXAMPLE
    .\Tools\New-DriverPackage.ps1
#>
[CmdletBinding()]
param(
    [string] $SysPath,
    [string] $CertPath,
    [string] $OutputDir
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $SysPath)  { $SysPath  = Join-Path $repoRoot 'build\kernel\SudoNativeCore.sys' }
if (-not $CertPath) { $CertPath = Join-Path $repoRoot '.certs\SudoNativeTestSigning.cer' }
if (-not $OutputDir) { $OutputDir = Join-Path $repoRoot 'deploy\driver' }

function Write-Ok { param([string] $T) Write-Host ('  OK   ' + $T) -ForegroundColor Green }
function Write-Bad { param([string] $T) Write-Host ('  失败 ' + $T) -ForegroundColor Red }

Write-Host ''
Write-Host '打驱动部署包' -ForegroundColor Cyan

if (-not (Test-Path -LiteralPath $SysPath)) {
    Write-Bad ('找不到驱动：' + $SysPath)
    Write-Host '  先构建：cmake --build <build> --config Release --target SudoNativeCore'
    exit 2
}
if (-not (Test-Path -LiteralPath $CertPath)) {
    Write-Bad ('找不到证书：' + $CertPath)
    Write-Host '  先执行 Tools\Sign-Driver.ps1（会生成 .certs\SudoNativeTestSigning.cer）'
    exit 2
}

# 签名复核：没签名就不许打包
$signature = Get-AuthenticodeSignature -LiteralPath $SysPath
if ($signature.Status -ne 'Valid' -or -not $signature.SignerCertificate) {
    Write-Bad ('驱动未签名或签名无效（' + $signature.Status + '），拒绝打包')
    Write-Host '  先执行 Tools\Sign-Driver.ps1 再打包'
    exit 577
}
Write-Ok ('驱动签名有效，签名者 ' + $signature.SignerCertificate.Subject)

$signTool = Get-Command signtool.exe -ErrorAction SilentlyContinue
if ($signTool) {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $signTool.Source verify /kp $SysPath 2>&1 | Out-Null
        $kpOk = ($LASTEXITCODE -eq 0)
    }
    catch { $kpOk = $false }
    finally { $ErrorActionPreference = $previous }

    if ($kpOk) { Write-Ok 'signtool verify /kp 通过（已链到微软根）' }
    else { Write-Host '  提示：/kp 未通过属正常——自签驱动链不到微软根，测试签名模式下由目标机受信任根放行' }
}

if (-not (Test-Path -LiteralPath $OutputDir)) {
    New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
}

Copy-Item -LiteralPath $SysPath -Destination (Join-Path $OutputDir 'SudoNativeCore.sys') -Force
Copy-Item -LiteralPath $CertPath -Destination (Join-Path $OutputDir 'SudoNativeTestSigning.cer') -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Deploy\Install-Driver.ps1')   -Destination (Join-Path $OutputDir 'Install-Driver.ps1') -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Deploy\Uninstall-Driver.ps1') -Destination (Join-Path $OutputDir 'Uninstall-Driver.ps1') -Force

$readme = @'
SudoNative 内核驱动（测试签名版）部署说明
==========================================

这个包里的 SudoNativeCore.sys 已经用 "CN=SudoNative Test Signing" 自签证书签过名，
可以拷到别的机器上直接用，但目标机必须开"测试签名模式"，否则内核会以 577 拒绝加载。
这不会绕过 Secure Boot：Secure Boot 开着的机器无法开启测试签名，只能用虚拟机或正式签名。

三步装好
--------
1) 把整个文件夹拷到目标机（路径随意，别放在会被清理的临时目录）。

2) 用【管理员】PowerShell 进到该目录，先自查：
       powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly

3) 按自查结果执行安装：
   3.1 若提示 testsigning 未开启：
       powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -EnableTestSigning
       然后【重启】机器。
   3.2 重启后再执行安装并加载：
       powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -Start

   AppDir 必须指向 SudoNative.exe 所在目录：主程序只查 exe 同目录和 <exe>\kernel\ 两个位置，
   驱动会被放到 <AppDir>\kernel\SudoNativeCore.sys。

4) 卸载：
       powershell -ExecutionPolicy Bypass -File .\Uninstall-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -RemoveFiles

错误码对照
----------
577  未签名 / 签名无效（被改动过）        -> 回开发机重跑 Tools\Sign-Driver.ps1，重新打包
1275 驱动被系统阻止                      -> 检查内核隔离/内存完整性、驱动阻止列表、安全软件
1260 服务被策略禁用                      -> 组策略或安全软件禁止驱动服务启动
4551 命中 Windows 驱动策略               -> 2026-04 起系统默认只认微软签名，自签被拦；改用虚拟机或正式签名
5    拒绝访问                            -> 没用管理员身份运行

安全边界
--------
- 驱动是测试签名，等同"实验用途"，不要在别人的生产机上长期加载。
- 不要为了装它去关闭 Secure Boot、内存完整性或删除系统驱动策略；那是拆安全基线。
- 主程序在驱动缺失时会显示"内核组件不可用"并禁用相关按钮，这是设计行为，不是故障。
'@
$readme | Set-Content -LiteralPath (Join-Path $OutputDir 'README.txt') -Encoding UTF8

$manifest = @()
$manifest += 'package=SudoNative driver (test signed)'
$manifest += ('created=' + (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))
$manifest += ('cert_subject=' + $signature.SignerCertificate.Subject)
$manifest += ('cert_thumbprint=' + $signature.SignerCertificate.Thumbprint)
$manifest += ('sys_sha256=' + (Get-FileHash -LiteralPath (Join-Path $OutputDir 'SudoNativeCore.sys') -Algorithm SHA256).Hash)
$manifest += ('cer_sha256=' + (Get-FileHash -LiteralPath (Join-Path $OutputDir 'SudoNativeTestSigning.cer') -Algorithm SHA256).Hash)
$manifest | Set-Content -LiteralPath (Join-Path $OutputDir 'package-manifest.txt') -Encoding UTF8

Write-Host ''
Get-ChildItem -LiteralPath $OutputDir | Select-Object Name, Length | Format-Table -AutoSize | Out-String | Write-Host
Write-Host ('PACKAGE_RESULT=OK  ' + $OutputDir) -ForegroundColor Green
Write-Host '目标机三步：VerifyOnly 自查 -> (必要时 -EnableTestSigning 并重启) -> 安装 -Start'
exit 0
