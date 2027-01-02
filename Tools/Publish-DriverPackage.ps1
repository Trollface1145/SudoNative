<#
.SYNOPSIS
    把已签名的驱动打成分发包（zip + SHA256SUMS），可选直传 GitHub Release 附件。

.DESCRIPTION
    一条命令走完"打包 -> 算哈希 -> 打印可直接贴给别人的校验值"，加 -Upload 时再直传 Release。
    不签名、不编译、不加载驱动：签名由 Tools\Sign-Driver.ps1 负责，本脚本只搬运已签名产物。

    产物（默认 deploy\）：
      SudoNativeCore-<版本>-testsigned-x64.zip   分发包，里面含 sys / cer / 安装脚本 / README / manifest
      <同名>.zip.sha256                          单行哈希，便于对账

.PARAMETER Version
    包名里的版本号，默认读 CMakeLists.txt 的 project(... VERSION x.y.z)。

.PARAMETER OutputDir
    zip 输出目录，默认 <仓库>\deploy（该目录被 .gitignore 忽略，不进 Git）。

.PARAMETER Upload
    打包后直传 GitHub Release 附件。

.PARAMETER Repo
    owner/name，默认 Trollface1145/SudoNative。

.PARAMETER Tag
    Release 标签名，默认 v<版本>。

.PARAMETER Token
    GitHub PAT（需 repo 写权限）。不传时读 $env:GITHUB_TOKEN。

.PARAMETER CreateRelease
    Release 不存在时创建一个草稿 Release（附件随后传上去，由人到网页点发布）。

.EXAMPLE
    .\Tools\Publish-DriverPackage.ps1

.EXAMPLE
    .\Tools\Publish-DriverPackage.ps1 -Upload -Token $env:GITHUB_TOKEN
#>
[CmdletBinding()]
param(
    [string] $Version,
    [string] $OutputDir,
    [switch] $Upload,
    [string] $Repo = 'Trollface1145/SudoNative',
    [string] $Tag,
    [string] $Token,
    [switch] $CreateRelease
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $OutputDir) { $OutputDir = Join-Path $repoRoot 'deploy' }

if (-not $Version) {
    $cmake = Join-Path $repoRoot 'CMakeLists.txt'
    if (Test-Path -LiteralPath $cmake) {
        $match = Select-String -LiteralPath $cmake -Pattern 'project\s*\(\s*SudoNative\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)' |
                 Select-Object -First 1
        if ($match) { $Version = $match.Matches[0].Groups[1].Value }
    }
}
if (-not $Version) { $Version = '0.0.0' }
if (-not $Tag) { $Tag = 'v' + $Version }

function Write-Ok { param([string] $T) Write-Host ('  OK   ' + $T) -ForegroundColor Green }
function Write-Warn2 { param([string] $T) Write-Host ('  注意 ' + $T) -ForegroundColor Yellow }
function Write-Bad { param([string] $T) Write-Host ('  失败 ' + $T) -ForegroundColor Red }

Write-Host ''
Write-Host ('驱动分发包：v' + $Version) -ForegroundColor Cyan

# ---------- 1. 目录包（交给 New-DriverPackage.ps1，保证和手动部署的内容一致）
$packageDir = Join-Path $repoRoot 'deploy\driver'
$packScript = Join-Path $PSScriptRoot 'New-DriverPackage.ps1'
if (-not (Test-Path -LiteralPath $packScript)) {
    Write-Bad '找不到 Tools\New-DriverPackage.ps1'
    exit 2
}

Write-Host '[1/4] 生成目录包（会复核签名）'
& $packScript | Out-Host
if (-not (Test-Path -LiteralPath (Join-Path $packageDir 'SudoNativeCore.sys'))) {
    Write-Bad '目录包里没有 SudoNativeCore.sys'
    exit 2
}

# ---------- 2. 打 zip
Write-Host '[2/4] 压缩'
if (-not (Test-Path -LiteralPath $OutputDir)) { New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null }

$sumsPath = Join-Path $packageDir 'SHA256SUMS.txt'
if (Test-Path -LiteralPath $sumsPath) { Remove-Item -LiteralPath $sumsPath -Force }
# 清单自身不参与自己的哈希（否则第二次打包会把上一版的 SHA256SUMS.txt 算进去）
$files = Get-ChildItem -LiteralPath $packageDir -File | Where-Object { $_.Name -ne 'SHA256SUMS.txt' } | Sort-Object Name
$sums = foreach ($file in $files) {
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    '{0}  {1}' -f $hash, $file.Name
}
$sums | Set-Content -LiteralPath $sumsPath -Encoding ASCII

$zipName = 'SudoNativeCore-' + $Version + '-testsigned-x64.zip'
$zipPath = Join-Path $OutputDir $zipName
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }

Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [System.IO.Compression.ZipFile]::Open($zipPath, 'Create')
try {
    foreach ($file in (Get-ChildItem -LiteralPath $packageDir -File | Sort-Object Name)) {
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive, $file.FullName, $file.Name, [System.IO.Compression.CompressionLevel]::Optimal)
    }
} finally {
    $archive.Dispose()
}

$zipHash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$zipSize = (Get-Item -LiteralPath $zipPath).Length
Set-Content -LiteralPath ($zipPath + '.sha256') -Value ($zipHash + '  ' + $zipName) -Encoding ASCII
Write-Ok ($zipName + '（' + $zipSize + ' 字节）')
Write-Host ('      sha256 ' + $zipHash)

# ---------- 3. 内容自检：解压到临时目录后逐项对哈希
Write-Host '[3/4] 包内自检'
# 解压自检放在仓库 deploy\ 下（不落临时目录：系统临时目录里的驱动文件容易被安全软件拦）
$verifyDir = Join-Path $OutputDir ('_verify_' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $verifyDir -Force | Out-Null
try {
    [System.IO.Compression.ZipFile]::ExtractToDirectory($zipPath, $verifyDir)
    $bad = 0
    foreach ($line in (Get-Content -LiteralPath (Join-Path $verifyDir 'SHA256SUMS.txt'))) {
        if (-not $line.Trim()) { continue }
        $parts = $line -split '\s+', 2
        $expect = $parts[0]
        $name = $parts[1]
        $actual = (Get-FileHash -LiteralPath (Join-Path $verifyDir $name) -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($expect -ne $actual) { $bad++; Write-Bad ('哈希不符：' + $name) }
    }
    $entryCount = (Get-ChildItem -LiteralPath $verifyDir -File).Count
    if ($bad -eq 0) { Write-Ok ('包内 ' + $entryCount + ' 个文件哈希全部一致') }
    else { exit 3 }
} finally {
    Remove-Item -LiteralPath $verifyDir -Recurse -Force -ErrorAction SilentlyContinue
}

# ---------- 4. 可选：直传 Release 附件
Write-Host '[4/4] 上传'
if (-not $Upload) {
    Write-Host '  未指定 -Upload：只留在 deploy\ 下，手动拖到 Release 即可'
    Write-Host ''
    Write-Host ('PUBLISH_RESULT=OK  ' + $zipPath) -ForegroundColor Green
    exit 0
}

if (-not $Token) { $Token = $env:GITHUB_TOKEN }
if (-not $Token) {
    Write-Bad '没有 token：加 -Token <PAT> 或设置 $env:GITHUB_TOKEN'
    Write-Host 'PUBLISH_RESULT=NO_TOKEN'
    exit 4
}

$headers = @{
    Authorization          = 'Bearer ' + $Token
    Accept                 = 'application/vnd.github+json'
    'X-GitHub-Api-Version' = '2022-11-28'
    'User-Agent'           = 'SudoNative-Publish'
}
$apiBase = 'https://api.github.com/repos/' + $Repo

$release = $null
try {
    $release = Invoke-RestMethod -Uri ($apiBase + '/releases/tags/' + $Tag) -Headers $headers -Method Get
} catch {
    $release = $null
}

if (-not $release) {
    if (-not $CreateRelease) {
        Write-Bad ('远端没有标签 ' + $Tag + ' 的 Release')
        Write-Host '  先推标签并在网页上建 Release，或加 -CreateRelease 让本脚本建草稿'
        Write-Host 'PUBLISH_RESULT=NO_RELEASE'
        exit 5
    }
    $body = @{ tag_name = $Tag; name = ('SudoNative ' + $Version); draft = $true; prerelease = $true } |
            ConvertTo-Json -Compress
    try {
        $release = Invoke-RestMethod -Uri ($apiBase + '/releases') -Headers $headers -Method Post `
                                     -ContentType 'application/json' -Body $body
        Write-Ok ('已创建草稿 Release：' + $release.html_url)
    } catch {
        Write-Bad ('创建 Release 失败：' + $_.Exception.Message)
        Write-Host 'PUBLISH_RESULT=CREATE_FAILED'
        exit 5
    }
}

$uploadUrl = $release.upload_url -replace '\{.*$', ''
$uploadUrl = $uploadUrl + '?name=' + [Uri]::EscapeDataString($zipName)
try {
    $result = Invoke-RestMethod -Uri $uploadUrl -Headers $headers -Method Post `
                                -ContentType 'application/octet-stream' -InFile $zipPath
    Write-Ok ('已上传附件：' + $result.browser_download_url)
} catch {
    Write-Bad ('上传失败：' + $_.Exception.Message)
    Write-Host '  常见原因：token 缺 repo 权限 / Release 已冻结 / 同名附件已存在（先在网页删掉）'
    Write-Host 'PUBLISH_RESULT=UPLOAD_FAILED'
    exit 5
}

Write-Host ''
Write-Host ('PUBLISH_RESULT=OK  ' + $result.browser_download_url) -ForegroundColor Green
exit 0
