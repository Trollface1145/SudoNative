<#
.SYNOPSIS
    给 SudoNative 内核驱动做测试签名（一条命令走完：证书 -> 信任 -> 签名 -> 校验）。

.DESCRIPTION
    Windows x64 的 testsigning 模式并不"放行未签名驱动"：即使 bcdedit /set testsigning on，
    内核仍要求 .sys 至少带一个有效签名，且签它的证书要被本机信任，否则 StartServiceW /
    NtLoadDriver 会返回 577（ERROR_INVALID_IMAGE_HASH）。本脚本把这几步固定下来：

      1. 定位 signtool.exe
      2. 复用已有测试证书（.certs\SudoNativeTestSigning.pfx）；没有就新建一张自签代码签名证书
      3. 把公钥证书导进"本地计算机\受信任的根证书颁发机构"和"受信任的发布者"
      4. 给 build\kernel\SudoNativeCore.sys 做内嵌签名（SHA-256 + 时间戳）
      5. 用 signtool verify /kp（内核策略）复核
      6. 在驱动已加载的情况下，把签名后的 sys 同步到 bin\Release\kernel（被占用时给出处理办法）

    cert 只在"新建"时生成一次；之后每次都是复用，所以换机器部署只需要分发 .cer。

.PARAMETER DriverPath
    要签名的 .sys 路径，可给多个；不给则自动找 build\kernel 与 bin\Release\kernel 下的驱动。

.PARAMETER Subject
    测试证书主题，保持稳定才能复用；默认 CN=SudoNative Test Signing。

.PARAMETER CertDir
    证书存放目录，默认仓库根下的 .certs（已被 .gitignore 忽略，私钥不进库）。

.PARAMETER EnableTestSigning
    同时执行 bcdedit /set testsigning on（需管理员，重启后生效）。

.PARAMETER SkipMachineTrust
    只导入 CurrentUser 信任区，不动 LocalMachine；仅用于排查证书污染。

.PARAMETER RenewCertificate
    丢弃现有 .pfx，重新生成一张证书（换证书后所有已部署机器都要重新导入 .cer）。

.PARAMETER NoTimestamp
    不申请时间戳（离线环境用；证书过期后签名会失效）。

.EXAMPLE
    # 最常用：签名 + 校验 + 同步到程序目录
    .\Tools\Sign-Driver.ps1

.EXAMPLE
    # 顺带打开测试签名模式（管理员，需重启）
    .\Tools\Sign-Driver.ps1 -EnableTestSigning
#>
[CmdletBinding()]
param(
    [string[]] $DriverPath,
    [string] $Subject = 'CN=SudoNative Test Signing',
    [string] $CertDir,
    [switch] $EnableTestSigning,
    [switch] $SkipMachineTrust,
    [switch] $RenewCertificate,
    [switch] $NoTimestamp
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$Script:RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Script:Log = New-Object System.Collections.Generic.List[string]

function Write-Step {
    param([int] $Index, [int] $Total, [string] $Text)
    Write-Host ''
    Write-Host ("[{0}/{1}] {2}" -f $Index, $Total, $Text) -ForegroundColor Cyan
}
function Write-Ok   { param([string] $Text) Write-Host ("      OK  " + $Text) -ForegroundColor Green }
function Write-Warn2 { param([string] $Text) Write-Host ("      警告 " + $Text) -ForegroundColor Yellow }
function Write-Bad  { param([string] $Text) Write-Host ("      失败 " + $Text) -ForegroundColor Red }

function Test-Admin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# ---------------------------------------------------------------------------
# signtool 定位：环境变量 -> PATH -> Windows Kits 扫描（取版本号最大的那个）
# ---------------------------------------------------------------------------
function Find-SignTool {
    if ($env:SN_SIGNTOOL -and (Test-Path -LiteralPath $env:SN_SIGNTOOL)) {
        return (Resolve-Path -LiteralPath $env:SN_SIGNTOOL).Path
    }
    $onPath = Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }

    $roots = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'),
        (Join-Path $env:ProgramFiles 'Windows Kits\10\bin'),
        'E:\WindowsKits\10\bin',
        'E:\Windows Kits\10\bin'
    ) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -Unique

    $found = @()
    foreach ($root in $roots) {
        foreach ($versionDir in (Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue)) {
            $candidate = Join-Path $versionDir.FullName 'x64\signtool.exe'
            if (Test-Path -LiteralPath $candidate) { $found += (Get-Item -LiteralPath $candidate) }
        }
    }
    if ($found.Count -eq 0) {
        throw '找不到 signtool.exe。请安装 Windows SDK/WDK，或设置环境变量 SN_SIGNTOOL 指向它。'
    }
    return ($found | Sort-Object FullName -Descending | Select-Object -First 1).FullName
}

# ---------------------------------------------------------------------------
# 证书：优先复用 .pfx；其次复用证书库里的同主题证书（导出成 .pfx）；最后新建
# ---------------------------------------------------------------------------
function New-TestCertificate {
    param([string] $PfxPath, [string] $CerPath, [string] $CertSubject, [securestring] $Password)

    # 自签根：BasicConstraints=CA:true 且 pathlen=0，才能作为"受信任的根"安装
    $rsa = [System.Security.Cryptography.RSA]::Create(2048)
    try {
        $request = New-Object System.Security.Cryptography.X509Certificates.CertificateRequest(
            $CertSubject,
            $rsa,
            [System.Security.Cryptography.HashAlgorithmName]::SHA256,
            [System.Security.Cryptography.RSASignaturePadding]::Pkcs1)

        $request.CertificateExtensions.Add(
            (New-Object System.Security.Cryptography.X509Certificates.X509BasicConstraintsExtension($true, $false, 0, $true)))
        $request.CertificateExtensions.Add(
            (New-Object System.Security.Cryptography.X509Certificates.X509KeyUsageExtension(
                [System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::DigitalSignature, $true)))

        $oids = New-Object System.Security.Cryptography.OidCollection
        [void]$oids.Add((New-Object System.Security.Cryptography.Oid('1.3.6.1.5.5.7.3.3')))  # Code Signing
        $request.CertificateExtensions.Add(
            (New-Object System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension($oids, $false)))

        $request.CertificateExtensions.Add(
            (New-Object System.Security.Cryptography.X509Certificates.X509SubjectKeyIdentifierExtension($request.PublicKey, $false)))

        $cert = $request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddYears(10))
        [System.IO.File]::WriteAllBytes($PfxPath, $cert.Export(
            [System.Security.Cryptography.X509Certificates.X509ContentType]::Pfx, $Password))
        [System.IO.File]::WriteAllBytes($CerPath, $cert.Export(
            [System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
        return $cert
    }
    finally {
        $rsa.Dispose()
    }
}

function Get-UsableExistingCertificate {
    param([string] $CertSubject)

    $candidates = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $CertSubject -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date).AddDays(30) }
    if (-not $candidates) { return $null }

    # 优先挑"本机已经信任"的那张，省得签名后又要重新导一遍信任
    $trusted = Get-ChildItem Cert:\LocalMachine\TrustedPublisher -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $CertSubject } | ForEach-Object { $_.Thumbprint }
    $preferred = $candidates | Where-Object { $trusted -contains $_.Thumbprint } | Select-Object -First 1
    if ($preferred) { return $preferred }
    return ($candidates | Select-Object -First 1)
}

function Get-OrCreateCertificate {
    param([string] $CertDirectory, [string] $CertSubject, [string] $PlainPassword, [bool] $ForceRenew)

    if (-not (Test-Path -LiteralPath $CertDirectory)) {
        New-Item -ItemType Directory -Path $CertDirectory -Force | Out-Null
    }
    $pfxPath = Join-Path $CertDirectory 'SudoNativeTestSigning.pfx'
    $cerPath = Join-Path $CertDirectory 'SudoNativeTestSigning.cer'
    $secure = ConvertTo-SecureString -String $PlainPassword -AsPlainText -Force

    if (-not $ForceRenew) {
        if (Test-Path -LiteralPath $pfxPath) {
            try {
                $existing = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2(
                    $pfxPath, $secure,
                    [System.Security.Cryptography.X509Certificates.X509KeyStorageFlags]::EphemeralKeySet)
                if ($existing.Subject -eq $CertSubject -and $existing.NotAfter -gt (Get-Date).AddDays(30)) {
                    if (-not (Test-Path -LiteralPath $cerPath)) {
                        [System.IO.File]::WriteAllBytes($cerPath, $existing.Export(
                            [System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
                    }
                    Write-Ok ("复用 .certs 内证书 " + $existing.Thumbprint)
                    return @{ Cert = $existing; Pfx = $pfxPath; Cer = $cerPath; Password = $PlainPassword; Created = $false }
                }
            }
            catch {
                Write-Warn2 ("现有 pfx 不可复用，将重建：" + $_.Exception.Message)
            }
        }

        # 证书库里已经有一张本机信任的同主题证书：直接导出复用，避免又生一张"同名证书"
        $reuse = Get-UsableExistingCertificate -CertSubject $CertSubject
        if ($reuse) {
            try {
                Export-PfxCertificate -Cert ("Cert:\CurrentUser\My\" + $reuse.Thumbprint) -FilePath $pfxPath -Password $secure | Out-Null
                Export-Certificate -Cert ("Cert:\CurrentUser\My\" + $reuse.Thumbprint) -FilePath $cerPath | Out-Null
                Write-Ok ("复用证书库里的证书并导出到 .certs " + $reuse.Thumbprint)
                return @{ Cert = $reuse; Pfx = $pfxPath; Cer = $cerPath; Password = $PlainPassword; Created = $false }
            }
            catch {
                Write-Warn2 ("导出证书库证书失败，将新建：" + $_.Exception.Message)
            }
        }
    }

    $cert = New-TestCertificate -PfxPath $pfxPath -CerPath $cerPath -CertSubject $CertSubject -Password $secure
    Write-Ok ("新建自签测试证书 " + $cert.Thumbprint)
    return @{ Cert = $cert; Pfx = $pfxPath; Cer = $cerPath; Password = $PlainPassword; Created = $true }
}

# ---------------------------------------------------------------------------
# 信任：LocalMachine（内核加载必需）+ CurrentUser（用户态签名校验用）
# ---------------------------------------------------------------------------
function Install-CertificateTrust {
    param([string] $CerPath, [bool] $SkipMachine)

    $imported = @()
    foreach ($store in @('Cert:\CurrentUser\Root', 'Cert:\CurrentUser\TrustedPublisher')) {
        try {
            Import-Certificate -FilePath $CerPath -CertStoreLocation $store | Out-Null
            $imported += $store
        }
        catch {
            Write-Warn2 ("导入 " + $store + " 失败：" + $_.Exception.Message)
        }
    }

    if (Test-Admin) {
        if ($SkipMachine) {
            Write-Warn2 '按 -SkipMachineTrust 要求跳过 LocalMachine 信任区导入'
        }
        else {
            foreach ($store in @('Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher')) {
                try {
                    Import-Certificate -FilePath $CerPath -CertStoreLocation $store | Out-Null
                    $imported += $store
                }
                catch {
                    Write-Warn2 ("导入 " + $store + " 失败：" + $_.Exception.Message)
                }
            }
        }
    }
    else {
        Write-Warn2 '当前不是管理员：LocalMachine 信任区没有导入，内核加载仍可能报 577'
        Write-Warn2 '请用管理员 PowerShell 重跑本脚本，或手工把 .cer 导入“本地计算机”的根与受信任发布者'
    }
    return $imported
}

# ---------------------------------------------------------------------------
# 签名目标解析
# ---------------------------------------------------------------------------
function Resolve-DriverTargets {
    param([string[]] $Explicit, [string] $RepoRoot)

    if ($Explicit -and $Explicit.Count -gt 0) {
        $resolved = foreach ($item in $Explicit) {
            $full = if ([System.IO.Path]::IsPathRooted($item)) { $item } else { Join-Path $RepoRoot $item }
            $full
        }
        return @($resolved | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | ForEach-Object { (Resolve-Path -LiteralPath $_).Path } | Select-Object -Unique)
    }

    $candidates = @(
        'build\kernel\SudoNativeCore.sys',
        'build\bin\Release\kernel\SudoNativeCore.sys'
    )
    return @($candidates |
        ForEach-Object { Join-Path $RepoRoot $_ } |
        Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        ForEach-Object { (Resolve-Path -LiteralPath $_).Path } |
        Select-Object -Unique)
}

function Invoke-SignOneFile {
    param([string] $SignTool, [string] $PfxPath, [string] $Password, [string] $File, [bool] $UseTimestamp)

    $sha = (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash
    Write-Host ("      待签：" + $File)
    Write-Host ("      体积：" + (Get-Item -LiteralPath $File).Length + " 字节，SHA256 " + $sha.Substring(0, 16) + "...")

    if ($UseTimestamp) {
        & $SignTool sign /fd sha256 /f $PfxPath /p $Password /tr http://timestamp.digicert.com /td sha256 $File | Out-Null
        if ($LASTEXITCODE -ne 0) {
            Write-Warn2 '带时间戳签名失败（可能无外网），改为不带时间戳重签'
            & $SignTool sign /fd sha256 /f $PfxPath /p $Password $File | Out-Null
        }
    }
    else {
        & $SignTool sign /fd sha256 /f $PfxPath /p $Password $File | Out-Null
    }
    if ($LASTEXITCODE -ne 0) { throw ("签名失败：" + $File + "，signtool 退出码 " + $LASTEXITCODE) }
    Write-Ok '已写入内嵌签名'
}

function Test-SignToolPolicy {
    param([string] $SignTool, [string] $File, [string] $Policy)

    # /kp 与 /pa 不能同时用（signtool 会报 "/kp cannot be used with ..."），必须分开调用。
    # 原生命令写 stderr 时在 Windows PowerShell 5.1 下会变成异常，这里临时放宽并吞掉。
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $SignTool verify $Policy $File 2>&1 | Out-Null
        return ($LASTEXITCODE -eq 0)
    }
    catch {
        return $false
    }
    finally {
        $ErrorActionPreference = $previous
    }
}

function Test-SignedDriver {
    param([string] $SignTool, [string] $File)

    $kernelPolicyOk = Test-SignToolPolicy -SignTool $SignTool -File $File -Policy '/kp'
    $userPolicyOk = Test-SignToolPolicy -SignTool $SignTool -File $File -Policy '/pa'

    $signature = Get-AuthenticodeSignature -LiteralPath $File
    return [pscustomobject]@{
        KernelPolicyOk = $kernelPolicyOk
        UserPolicyOk   = $userPolicyOk
        Status         = [string]$signature.Status
        Signer         = if ($signature.SignerCertificate) { $signature.SignerCertificate.Subject } else { '' }
        Thumbprint     = if ($signature.SignerCertificate) { $signature.SignerCertificate.Thumbprint } else { '' }
    }
}

# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------
$totalSteps = 6
Write-Host ''
Write-Host 'SudoNative 驱动测试签名' -ForegroundColor White
Write-Host ("仓库：" + $Script:RepoRoot)

Write-Step 1 $totalSteps '定位 signtool.exe'
$signTool = Find-SignTool
Write-Ok $signTool

Write-Step 2 $totalSteps '准备测试证书'
if (-not $CertDir) { $CertDir = Join-Path $Script:RepoRoot '.certs' }
$plainPassword = 'SudoNative-TestSigning-LocalOnly'
$certInfo = Get-OrCreateCertificate -CertDirectory $CertDir -CertSubject $Subject -PlainPassword $plainPassword -ForceRenew $RenewCertificate.IsPresent
Write-Host ("      主题：" + $certInfo.Cert.Subject)
Write-Host ("      有效至：" + $certInfo.Cert.NotAfter.ToString('yyyy-MM-dd'))
Write-Host ("      公钥证书：" + $certInfo.Cer)
Write-Host ("      私钥 pfx：" + $certInfo.Pfx + "（仅开发机保留，不要提交进 Git）")

Write-Step 3 $totalSteps '把证书装入信任区'
$stores = Install-CertificateTrust -CerPath $certInfo.Cer -SkipMachine $SkipMachineTrust.IsPresent
Write-Ok ("已导入：" + ($stores -join '、'))

Write-Step 4 $totalSteps '查找待签名的驱动'
$targets = Resolve-DriverTargets -Explicit $DriverPath -RepoRoot $Script:RepoRoot
if (-not $targets -or $targets.Count -eq 0) {
    Write-Bad '没有找到 SudoNativeCore.sys'
    Write-Host '      先构建驱动：& "E:\CMake\bin\cmake.exe" --build D:\SudoNative\build --config Release --target SudoNativeCore'
    exit 2
}
$targets | ForEach-Object { Write-Host ("      " + $_) }

Write-Step 5 $totalSteps '签名'
foreach ($file in $targets) {
    Invoke-SignOneFile -SignTool $signTool -PfxPath $certInfo.Pfx -Password $plainPassword -File $file -UseTimestamp (-not $NoTimestamp.IsPresent)
}

Write-Step 6 $totalSteps '签名复核（Authenticode + 用户态策略；/kp 仅作参考）'
$report = @()
$allOk = $true
foreach ($file in $targets) {
    $result = Test-SignedDriver -SignTool $signTool -File $file
    # 通过标准：签名链有效（Authenticode=Valid）且用户态策略通过。
    # 自签驱动永远无法通过 /kp（内核策略要求链到 Microsoft 根），所以 /kp 只作参考信息。
    $fileOk = ($result.Status -eq 'Valid') -and $result.UserPolicyOk
    $report += [pscustomobject]@{
        文件         = (Split-Path -Leaf $file)
        PATH         = $file
        Authenticode = $result.Status
        用户态策略   = if ($result.UserPolicyOk) { '通过' } else { '未通过' }
        内核策略kp   = if ($result.KernelPolicyOk) { '通过（已链到微软根）' } else { '不适用：自签链不到微软根，测试签名模式下由受信任根放行' }
        签名者       = $result.Signer
        结论         = if ($fileOk) { '可用' } else { '不可用' }
    }
    if (-not $fileOk) { $allOk = $false }
}

$report | Format-List | Out-String | Write-Host
Write-Host '      说明：signtool verify /kp 报 "Signing Cert does not chain to a Microsoft Root Cert" 属预期——'
Write-Host '            那是正式签名（WHQL/attestation）才要求的；测试签名由内核在 testsigning 模式下按本机受信任根放行。'

# 同步到程序目录：驱动正在运行时文件被占用，给出显式处理办法
$builtSys = Join-Path $Script:RepoRoot 'build\kernel\SudoNativeCore.sys'
$binSys = Join-Path $Script:RepoRoot 'build\bin\Release\kernel\SudoNativeCore.sys'
if ((Test-Path -LiteralPath $builtSys) -and (Test-Path -LiteralPath (Split-Path -Parent $binSys))) {
    try {
        Copy-Item -LiteralPath $builtSys -Destination $binSys -Force
        Write-Ok '已把签名后的 SudoNativeCore.sys 同步到 build\bin\Release\kernel\'
    }
    catch {
        Write-Warn2 '同步到 build\bin\Release\kernel 失败（驱动可能正被加载占用）：' 
        Write-Host '         sc.exe stop SudoNativeCore   然后重跑本脚本的同步，或重跑整个脚本'
    }
}

# 测试签名模式状态
$bcdLine = $null
# 用绝对路径：PATH 被裁剪（缺少 System32）时裸 bcdedit 会找不到，从而误报"未开启"
$bcdExe = Join-Path $env:SystemRoot 'System32\bcdedit.exe'
if (-not (Test-Path -LiteralPath $bcdExe)) { $bcdExe = 'bcdedit' }
try { $bcdLine = & $bcdExe /enum "{current}" 2>$null | Select-String -Pattern 'testsigning' } catch { $bcdLine = $null }
$testSigningKnown = $null -ne $bcdLine
$testSigningOn = [bool]($testSigningKnown -and ($bcdLine.ToString() -match 'Yes'))
Write-Host ''
if ($testSigningOn) {
    Write-Ok '本机已开启 testsigning'
}
elseif (-not $testSigningKnown) {
    Write-Warn2 '读不到 bcdedit 状态（可能不是管理员）：无法确认 testsigning 是否开启'
}
else {
    Write-Warn2 '本机未开启 testsigning：Load 时仍会报 577'
    Write-Host '         需要时执行：bcdedit /set testsigning on（管理员，重启生效）'
}
if ($EnableTestSigning) {
    if (-not (Test-Admin)) { throw '开启测试签名需要管理员 PowerShell。' }
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & $bcdExe /set testsigning on | Out-Null; $bcdExit = $LASTEXITCODE }
    catch { $bcdExit = -1 }
    finally { $ErrorActionPreference = $previous }
    if ($bcdExit -ne 0) { throw ('bcdedit 失败，退出码 ' + $bcdExit + '（Secure Boot 开启时会拒绝修改）') }
    Write-Ok '已设置 testsigning on，重启后生效'
}

# Secure Boot 提示：开着就没法开测试签名
try {
    if (Confirm-SecureBootUEFI -ErrorAction Stop) {
        Write-Warn2 '本机 Secure Boot 处于开启状态：测试签名驱动无法加载（testsigning 也开不出来）'
    }
}
catch { }

Write-Host ''
if ($allOk) {
    Write-Host ('SIGN_RESULT=OK  已签名 ' + $targets.Count + ' 个文件') -ForegroundColor Green
    Write-Host ('下一步：.\Tools\New-DriverPackage.ps1  生成可直接拷到目标机的部署包')
    exit 0
}
Write-Host 'SIGN_RESULT=FAILED  存在未通过内核策略复核的文件' -ForegroundColor Red
exit 1
