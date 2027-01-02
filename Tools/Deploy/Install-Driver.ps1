<#
.SYNOPSIS
    在目标机上安装并加载 SudoNative 内核驱动（测试签名版）。
    一条命令走完：检查签名 -> 导入信任 -> 内核策略复核 -> 检查测试签名模式 -> 拷贝 -> 建服务 -> 启动。

.DESCRIPTION
    前置条件（缺一不可）：
      a) .sys 已在开发机做过测试签名（Tools\Sign-Driver.ps1），随包分发
      b) 目标机信任签名证书（本脚本自动导入 .cer）
      c) 目标机开启测试签名模式：bcdedit /set testsigning on + 重启，且 Secure Boot 关闭

    "启用测试签名"不等于"放行未签名驱动"：内核仍要求 .sys 带有效签名，否则报 577。

    失败按错误码给原因，而不是统一报失败：
      577  未签名 / 签名无效（或被改动过）
      1275 驱动被系统阻止（内核隔离 / 驱动阻止列表 / 安全软件）
      1260 服务被策略禁用
      4551 命中 Windows 驱动策略（2026-04 起默认只认微软签名）

.PARAMETER SysPath
    驱动文件，默认脚本同目录 SudoNativeCore.sys。

.PARAMETER CertPath
    签名证书（公钥），默认脚本同目录 SudoNativeTestSigning.cer。

.PARAMETER AppDir
    SudoNative 主程序目录。驱动放到 <AppDir>\kernel\SudoNativeCore.sys，
    因为主程序只在 exe 同目录和 exe\kernel 里找驱动。默认 C:\Program Files\SudoNative。

.PARAMETER ServiceName
    SCM 服务名，必须与主程序一致，默认 SudoNativeCore。

.PARAMETER EnableTestSigning
    自动 bcdedit /set testsigning on；设置后要求重启，脚本会停在这里并给出提示。

.PARAMETER Start
    安装后立即启动服务并确认状态。默认只安装不启动。

.PARAMETER VerifyOnly
    只检查：签名有效？证书已信任？testsigning 已开？不拷贝、不建服务、不加载。

.PARAMETER Uninstall
    卸载：停止并删除服务，可配合 -RemoveFiles 删掉已拷贝的 .sys。

.EXAMPLE
    .\Install-Driver.ps1 -VerifyOnly
.EXAMPLE
    .\Install-Driver.ps1 -AppDir 'D:\SudoNative\build\bin\Release' -Start
.EXAMPLE
    .\Install-Driver.ps1 -Uninstall -RemoveFiles
#>
[CmdletBinding()]
param(
    [string] $SysPath,
    [string] $CertPath,
    [string] $AppDir = (Join-Path $env:ProgramFiles 'SudoNative'),
    [string] $ServiceName = 'SudoNativeCore',
    [string] $DisplayName = 'SudoNative Core (Test Signed)',
    [switch] $EnableTestSigning,
    [switch] $Start,
    [switch] $VerifyOnly,
    [switch] $Uninstall,
    [switch] $RemoveFiles
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$scriptDir = $PSScriptRoot
if (-not $SysPath)  { $SysPath  = Join-Path $scriptDir 'SudoNativeCore.sys' }
if (-not $CertPath) { $CertPath = Join-Path $scriptDir 'SudoNativeTestSigning.cer' }

function Write-Step { param([string] $Text) Write-Host ''; Write-Host $Text -ForegroundColor Cyan }
function Write-Ok   { param([string] $Text) Write-Host ('  OK   ' + $Text) -ForegroundColor Green }
function Write-Warn2 { param([string] $Text) Write-Host ('  警告 ' + $Text) -ForegroundColor Yellow }
function Write-Bad  { param([string] $Text) Write-Host ('  失败 ' + $Text) -ForegroundColor Red }

function Test-Admin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# 系统工具用绝对路径：PATH 被裁剪（缺少 System32）时裸 bcdedit / sc 会找不到
$script:BcdExe = Join-Path $env:SystemRoot 'System32\bcdedit.exe'
if (-not (Test-Path -LiteralPath $script:BcdExe)) { $script:BcdExe = 'bcdedit' }
$script:ScExe = Join-Path $env:SystemRoot 'System32\sc.exe'
if (-not (Test-Path -LiteralPath $script:ScExe)) { $script:ScExe = 'sc.exe' }

function Get-TestSigningState {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $line = & $script:BcdExe /enum "{current}" 2>$null | Select-String -Pattern 'testsigning'
        if (-not $line) { return $null }
        return [bool]($line.ToString() -match 'Yes')
    }
    catch { return $null }
    finally { $ErrorActionPreference = $previous }
}

function Get-SecureBootState {
    try { return (Confirm-SecureBootUEFI -ErrorAction Stop) } catch { return $null }
}

function Resolve-SignTool {
    $onPath = Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    $roots = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'),
        (Join-Path $env:ProgramFiles 'Windows Kits\10\bin')
    ) | Where-Object { $_ -and (Test-Path -LiteralPath $_) }
    $found = @()
    foreach ($root in $roots) {
        foreach ($dir in (Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue)) {
            $tool = Join-Path $dir.FullName 'x64\signtool.exe'
            if (Test-Path -LiteralPath $tool) { $found += (Get-Item -LiteralPath $tool) }
        }
    }
    if ($found.Count -eq 0) { return $null }
    return ($found | Sort-Object FullName -Descending | Select-Object -First 1).FullName
}

function Test-SignToolPolicy {
    param([string] $SignTool, [string] $File, [string] $Policy)
    # /kp 与 /pa 必须分开调用
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $SignTool verify $Policy $File 2>&1 | Out-Null
        return ($LASTEXITCODE -eq 0)
    }
    catch { return $false }
    finally { $ErrorActionPreference = $previous }
}

function Convert-ScErrorCode {
    param([int] $Code)
    switch ($Code) {
        0    { return '成功' }
        2    { return '2 文件不存在：binPath 指向的 .sys 不可访问' }
        5    { return '5 拒绝访问：请用管理员身份运行' }
        577  { return '577 未签名/签名无效：该 .sys 没有有效签名，或拷贝后被动过。回开发机重跑 Tools\Sign-Driver.ps1' }
        1275 { return '1275 驱动被系统阻止：检查内核隔离/内存完整性、驱动阻止列表或安全软件' }
        1260 { return '1260 服务被策略禁用：组策略或安全软件禁止启动该驱动服务' }
        1058 { return '1058 服务启动类型被禁用' }
        4551 { return '4551 命中 Windows 驱动策略：自签驱动被系统完整性策略拦截。请改用虚拟机，或获取微软 attestation 签名' }
        default { return ('未预期错误码 ' + $Code) }
    }
}

function Get-ServiceState {
    param([string] $Name)
    $svc = Get-Service -Name $Name -ErrorAction SilentlyContinue
    if (-not $svc) { return $null }
    return [pscustomobject]@{ Status = [string]$svc.Status; StartType = [string]$svc.StartType }
}

function Invoke-Sc {
    param([string[]] $Arguments)
    # sc.exe 写 stderr 时在 Windows PowerShell 5.1 下会抛异常，这里放宽以便读取退出码
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = & $script:ScExe @Arguments 2>&1
        return [pscustomobject]@{ Code = $LASTEXITCODE; Output = ($output -join "`n") }
    }
    catch {
        return [pscustomobject]@{ Code = -1; Output = $_.Exception.Message }
    }
    finally {
        $ErrorActionPreference = $previous
    }
}

# ===========================================================================
# 卸载
# ===========================================================================
if ($Uninstall) {
    if (-not (Test-Admin)) { Write-Bad '卸载需要管理员权限'; exit 5 }
    Write-Step ('卸载 ' + $ServiceName)
    $state = Get-ServiceState -Name $ServiceName
    if ($state) {
        if ($state.Status -eq 'Running') {
            $stop = Invoke-Sc @('stop', $ServiceName)
            Write-Host ('  停止：' + $stop.Output)
            Start-Sleep -Seconds 1
        }
        $delete = Invoke-Sc @('delete', $ServiceName)
        Write-Host ('  删除：' + $delete.Output)
        if ($delete.Code -ne 0) { Write-Bad ('删除失败，码 ' + $delete.Code); exit $delete.Code }
        Write-Ok '服务已删除'
    }
    else { Write-Ok '服务本来就不存在' }

    $target = Join-Path (Join-Path $AppDir 'kernel') 'SudoNativeCore.sys'
    if ($RemoveFiles -and (Test-Path -LiteralPath $target)) {
        try { Remove-Item -LiteralPath $target -Force; Write-Ok ('已删除 ' + $target) }
        catch { Write-Warn2 ('文件被占用，重启后再删：' + $_.Exception.Message) }
    }
    Write-Host ''
    Write-Host 'UNINSTALL_RESULT=OK'
    exit 0
}

# ===========================================================================
# 1) 文件
# ===========================================================================
Write-Host ''
Write-Host 'SudoNative 驱动安装（测试签名版）' -ForegroundColor White
if (-not (Test-Path -LiteralPath $SysPath))  { Write-Bad ('找不到驱动：' + $SysPath);  exit 2 }
if (-not (Test-Path -LiteralPath $CertPath)) { Write-Bad ('找不到证书：' + $CertPath); exit 2 }

$isAdmin = Test-Admin
$sysItem = Get-Item -LiteralPath $SysPath
Write-Step '1/6 驱动与证书'
Write-Host ('  驱动：' + $sysItem.FullName)
Write-Host ('  体积：' + $sysItem.Length + ' 字节')
Write-Host ('  SHA256：' + (Get-FileHash -LiteralPath $SysPath -Algorithm SHA256).Hash)
Write-Host ('  证书：' + $CertPath)

# ===========================================================================
# 2) 签名是否存在于文件里（不做链校验，链在导入信任后校验）
# ===========================================================================
Write-Step '2/6 检查内嵌签名'
$signature = Get-AuthenticodeSignature -LiteralPath $SysPath
Write-Host ('  Authenticode：' + $signature.Status)
if (-not $signature.SignerCertificate) {
    Write-Bad '这个 .sys 根本没有签名，内核会以 577 拒绝加载'
    Write-Host '  回开发机执行：.\Tools\Sign-Driver.ps1'
    exit 577
}
Write-Ok ('签名者：' + $signature.SignerCertificate.Subject)
Write-Host ('  指纹：' + $signature.SignerCertificate.Thumbprint)

# ===========================================================================
# 3) 证书信任
# ===========================================================================
Write-Step '3/6 导入证书信任'
if (-not $isAdmin) {
    Write-Warn2 '非管理员：跳过 LocalMachine 信任区（这是内核加载必需项，会报 577）'
}
else {
    foreach ($store in @('Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher')) {
        try {
            Import-Certificate -FilePath $CertPath -CertStoreLocation $store | Out-Null
            Write-Ok ('已导入 ' + $store)
        }
        catch { Write-Warn2 ('导入 ' + $store + ' 失败：' + $_.Exception.Message) }
    }
}

# ===========================================================================
# 4) 内核策略复核 + 测试签名模式
# ===========================================================================
Write-Step '4/6 签名链复核与测试签名模式'
# 判断"内核会不会收"的正确依据：签名链有效（Authenticode=Valid，说明根证书已被本机信任）
# + 该证书确实进了 LocalMachine 的 Root/TrustedPublisher。
# signtool verify /kp 只对正式签名（WHQL/attestation）有意义，自签必然报
# "Signing Cert does not chain to a Microsoft Root Cert"，所以只作为参考打印。
$chainOk = ($signature.Status -eq 'Valid')
if ($chainOk) {
    Write-Ok '签名链有效（Authenticode=Valid，根证书已在本机信任区）'
}
else {
    Write-Bad ('签名链无效（' + $signature.Status + '）：根证书没被本机信任，或文件被改动过')
    Write-Host '  处理：确认 .cer 已导入"本地计算机的根证书颁发机构 + 受信任的发布者"，或回开发机重新签名'
}

$signTool = Resolve-SignTool
if ($signTool) {
    if (Test-SignToolPolicy -SignTool $signTool -File $SysPath -Policy '/kp') {
        Write-Host '  signtool verify /kp：通过（已链到微软根）'
    }
    else {
        Write-Host '  signtool verify /kp：未通过（自签驱动属预期，测试签名模式下按受信任根放行）'
    }
    if (Test-SignToolPolicy -SignTool $signTool -File $SysPath -Policy '/pa') {
        Write-Host '  signtool verify /pa：通过'
    }
    else {
        Write-Warn2 'signtool verify /pa 未通过：签名链有问题，很可能会以 577 被拒'
    }
}
else {
    Write-Host '  本机无 signtool，跳过 /kp 与 /pa 参考检查'
}

$testSigning = Get-TestSigningState
$secureBoot = Get-SecureBootState
if ($secureBoot -eq $true) { Write-Warn2 'Secure Boot 已开启：测试签名驱动无法加载，testsigning 也改不动' }

if ($testSigning -eq $true) {
    Write-Ok 'testsigning = Yes'
    if ($VerifyOnly) {
        Write-Host ''
        if ($chainOk) { Write-Host 'VERIFY_RESULT=OK'; exit 0 }
        Write-Host 'VERIFY_RESULT=FAILED'; exit 1
    }
}
else {
    Write-Warn2 ('testsigning = ' + $(if ($null -eq $testSigning) { '未设置' } else { 'No' }))
    if ($EnableTestSigning) {
        if (-not $isAdmin) { Write-Bad '开启测试签名需要管理员'; exit 5 }
        $previous = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try { & $script:BcdExe /set testsigning on | Out-Null; $bcdExit = $LASTEXITCODE }
        catch { $bcdExit = -1 }
        finally { $ErrorActionPreference = $previous }
        if ($bcdExit -ne 0) {
            Write-Bad 'bcdedit 失败：Secure Boot 开启时会拒绝修改，请先在 BIOS 关闭 Secure Boot'
            exit 5
        }
        Write-Host ''
        Write-Host '已设置 testsigning on，需要重启一次。' -ForegroundColor Yellow
        Write-Host '  重启后重新运行本脚本（加 -Start）完成安装。'
        Write-Host '  TESTSIGNING_PENDING_REBOOT'
        exit 0
    }
    Write-Host ''
    Write-Host '请先（管理员）执行：bcdedit /set testsigning on  然后重启；' -ForegroundColor Yellow
    Write-Host '或加 -EnableTestSigning 让本脚本设置。'
    if ($VerifyOnly) { Write-Host ''; Write-Host 'VERIFY_RESULT=PENDING_TESTSIGNING' }
    exit 0
}

if (-not $isAdmin) { Write-Bad '安装驱动需要管理员：请以管理员身份运行 PowerShell'; exit 5 }

# ===========================================================================
# 5) 拷贝 + 建服务
# ===========================================================================
Write-Step '5/6 部署文件并创建服务'
$kernelDir = Join-Path $AppDir 'kernel'
if (-not (Test-Path -LiteralPath $kernelDir)) {
    New-Item -ItemType Directory -Path $kernelDir -Force | Out-Null
    Write-Ok ('已创建 ' + $kernelDir)
}
$targetSys = Join-Path $kernelDir 'SudoNativeCore.sys'
try {
    Copy-Item -LiteralPath $SysPath -Destination $targetSys -Force
    Write-Ok ('已拷贝到 ' + $targetSys)
}
catch {
    Write-Bad ('拷贝失败（驱动可能正在加载）：' + $_.Exception.Message)
    Write-Host '  先 sc.exe stop ' + $ServiceName + ' 再重试'
    exit 5
}

$existing = Invoke-Sc @('query', $ServiceName)
if ($existing.Code -eq 0) {
    $state = Get-ServiceState -Name $ServiceName
    if ($state -and $state.Status -eq 'Running') {
        Write-Host '  服务正在运行，先停止'
        Invoke-Sc @('stop', $ServiceName) | Out-Null
        Start-Sleep -Seconds 1
    }
    Write-Host '  服务已存在，删除旧登记后重建'
    $del = Invoke-Sc @('delete', $ServiceName)
    if ($del.Code -ne 0) { Write-Bad ('删除旧服务失败，码 ' + $del.Code); exit $del.Code }
}

# sc.exe 的参数必须拆成 "键=" 和 "值" 两个 token（键后面那个空格是语法要求），
# 拼成一个 "binPath= xxx" 字符串会被 sc 判为无效命令行（1639）。
$createArgs = @(
    'create', $ServiceName,
    'binPath=', $targetSys,
    'type=', 'kernel',
    'start=', 'demand',
    'DisplayName=', $DisplayName
)
$create = Invoke-Sc $createArgs
if ($create.Code -ne 0) {
    Write-Bad ('创建服务失败：' + (Convert-ScErrorCode -Code $create.Code))
    Write-Host ('  sc 输出：' + $create.Output)
    exit $create.Code
}
Write-Ok ('服务 ' + $ServiceName + ' -> ' + $targetSys)

# ===========================================================================
# 6) 启动（可选）
# ===========================================================================
Write-Step '6/6 启动与验证'
if (-not $Start) {
    Write-Ok '按未指定 -Start：只安装不加载（主程序的"部署内核组件"会走同一个服务）'
    Write-Host ''
    Write-Host 'INSTALL_RESULT=OK (not started)'
    exit 0
}

$startResult = Invoke-Sc @('start', $ServiceName)
if ($startResult.Code -ne 0) {
    Write-Bad ('启动失败：' + (Convert-ScErrorCode -Code $startResult.Code))
    Write-Host ('  sc 输出：' + $startResult.Output)
    Write-Host '  相关系统日志：Get-WinEvent -FilterHashtable @{LogName="System"; Id=7000,7001,7026} -MaxEvents 5'
    exit $startResult.Code
}

$state = $null
for ($i = 0; $i -lt 10; $i++) {
    Start-Sleep -Milliseconds 300
    $state = Get-ServiceState -Name $ServiceName
    if ($state -and $state.Status -eq 'Running') { break }
}
if ($state -and $state.Status -eq 'Running') {
    Write-Ok ('服务状态 ' + $state.Status + '，设备 \Device\SudoNativeCore 应可打开')
    Write-Host ''
    Write-Host 'INSTALL_RESULT=OK'
    exit 0
}

Write-Bad ('服务没有进入 Running（当前 ' + $(if ($state) { $state.Status } else { '未知' }) + '）')
Write-Host '  查看系统日志：Get-WinEvent -FilterHashtable @{LogName="System"; Id=7000,7001,7026} -MaxEvents 5'
exit 1
