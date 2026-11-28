# world - S20.1 资源库抓取脚本（Windows PowerShell 5.1）
#
# 设计目标：
#   * 可重复执行（幂等）：已下载且大小/SHA256 一致的资产直接跳过；
#   * 断点续传：curl -C - 逐文件续传，失败重试；半截文件保留为 .part；
#   * 校验：每个文件记录 size + SHA256，资产级再记录组合指纹；
#   * 许可守门：只接受清单里明确写 CC0 / CC-BY 的条目，其他一律拒绝；
#   * 原始包只落 G:\ResourceLibrary（不进 git），manifest 复制进仓库。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File Tools\resources\fetch_resources.ps1
#   ... -Only "hdri|character"          # 只抓名字匹配正则的条目
#   ... -Force                          # 重新下载
#   ... -Rehash                         # 只重算所有已有文件 SHA256
#   ... -OutRoot D:\Somewhere           # 换根目录（默认 G:\ResourceLibrary）
#
# 退出码：0 = 全部资产就绪；1 = 有失败（日志/控制台有明细）。

#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$CatalogPath = '',
    [string]$OutRoot = 'G:\ResourceLibrary',
    [string]$RepoManifest = 'E:\gameset\Art\Imported\Realistic\manifest.json',
    [string]$Only = '',
    [switch]$Force,
    [switch]$Rehash,
    [switch]$SkipExtract,
    [double]$MaxTotalGB = 8.0
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($CatalogPath)) {
    $scriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
    if ([string]::IsNullOrWhiteSpace($scriptRoot)) { $scriptRoot = (Get-Location).Path }
    $CatalogPath = Join-Path $scriptRoot 'catalog.json'
}
$script:Curl = 'curl.exe'
$script:ManifestPath = Join-Path $OutRoot 'manifest.json'
$script:LogPath = Join-Path $OutRoot 'fetch.log'
$script:UserAgent = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0 Safari/537.36'
$script:KenneySession = $null
$script:Failures = @()

function Write-Log {
    param([string]$Message, [string]$Level = 'INFO')
    $line = ('[{0}] [{1}] {2}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $Level, $Message)
    Write-Host $line
    Add-Content -Path $script:LogPath -Value $line -Encoding UTF8
}

function Get-Json {
    param([string]$Url, [int]$Attempts = 3)
    for ($i = 1; $i -le $Attempts; $i++) {
        try {
            return Invoke-RestMethod -Uri $Url -UseBasicParsing -TimeoutSec 60 -UserAgent $script:UserAgent
        } catch {
            if ($i -eq $Attempts) { throw }
            Start-Sleep -Seconds (2 * $i)
        }
    }
}

function Get-Sha256 {
    param([string]$Path)
    return (Get-FileHash -Path $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Get-Fingerprint {
    param($Files)
    $lines = @()
    foreach ($file in ($Files | Sort-Object { $_.path })) {
        $lines += ('{0}|{1}|{2}' -f $file.path, $file.size, $file.sha256)
    }
    $joined = ($lines -join "`n")
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $bytes = [System.Text.Encoding]::UTF8.GetBytes($joined)
        return ([System.BitConverter]::ToString($sha.ComputeHash($bytes)) -replace '-', '').ToLowerInvariant()
    } finally {
        $sha.Dispose()
    }
}

function Resolve-PolyHavenModel {
    param($Item)
    $data = Get-Json ('https://api.polyhaven.com/files/' + $Item.id)
    $res = $Item.res
    $node = $data.gltf.$res.gltf
    if ($null -eq $node) { throw ("Poly Haven model {0}: no gltf/{1}" -f $Item.id, $res) }
    $files = @()
    $mainName = Split-Path -Leaf ([Uri]$node.url).AbsolutePath
    $files += [pscustomobject]@{ rel = $mainName; url = $node.url; expected = [int64]$node.size }
    foreach ($prop in $node.include.PSObject.Properties) {
        $entry = $prop.Value
        $files += [pscustomobject]@{ rel = $prop.Name; url = $entry.url; expected = [int64]$entry.size }
    }
    return $files
}

function Resolve-PolyHavenHdri {
    param($Item)
    $data = Get-Json ('https://api.polyhaven.com/files/' + $Item.id)
    $node = $data.hdri.($Item.res).hdr
    if ($null -eq $node) { throw ("Poly Haven HDRI {0}: no hdri/{1}/hdr" -f $Item.id, $Item.res) }
    $name = Split-Path -Leaf ([Uri]$node.url).AbsolutePath
    return @([pscustomobject]@{ rel = $name; url = $node.url; expected = [int64]$node.size })
}

function Resolve-PolyHavenTexture {
    param($Item)
    $data = Get-Json ('https://api.polyhaven.com/files/' + $Item.id)
    $res = $Item.res
    $files = @()
    foreach ($map in $Item.maps) {
        $node = $data.$map.$res.jpg
        if ($null -eq $node) { throw ("Poly Haven texture {0}: no {1}/{2}/jpg" -f $Item.id, $map, $res) }
        $name = Split-Path -Leaf ([Uri]$node.url).AbsolutePath
        $files += [pscustomobject]@{ rel = $name; url = $node.url; expected = [int64]$node.size }
    }
    return $files
}

function Resolve-AmbientCg {
    param($Item)
    $zipName = ('{0}_{1}-JPG.zip' -f $Item.id, $Item.res)
    $url = 'https://ambientcg.com/get?file=' + $zipName
    $expected = [int64]0
    try {
        $head = Invoke-WebRequest -Uri $url -Method Head -UseBasicParsing -TimeoutSec 30 -UserAgent $script:UserAgent
        if ($head.Headers['Content-Length']) { $expected = [int64]$head.Headers['Content-Length'] }
    } catch {
        Write-Log ("ambientCG HEAD failed for {0}: {1}" -f $Item.id, $_.Exception.Message) 'WARN'
    }
    return @([pscustomobject]@{ rel = $zipName; url = $url; expected = $expected; extract = $true })
}

function Resolve-Kenney {
    param($Item)
    if ($null -eq $script:KenneySession) {
        $script:KenneySession = New-Object Microsoft.PowerShell.Commands.WebRequestSession
    }
    $referer = $Item.sourcePage
    # 先拿页面 cookie（download-link 需要 same-origin 会话）。
    $null = Invoke-WebRequest -Uri $referer -UseBasicParsing -TimeoutSec 60 -UserAgent $script:UserAgent -WebSession $script:KenneySession
    $json = Invoke-RestMethod -Uri ('https://kenney.nl/download-link/' + $Item.packId) -UseBasicParsing -TimeoutSec 60 `
        -UserAgent $script:UserAgent -WebSession $script:KenneySession -Headers @{ Referer = $referer }
    if (-not $json.url) { throw ("Kenney {0}: no signed url" -f $Item.name) }
    $zipName = ($Item.name + '.zip')
    $expected = [int64]0
    try {
        $head = Invoke-WebRequest -Uri $json.url -Method Head -UseBasicParsing -TimeoutSec 30 -UserAgent $script:UserAgent -WebSession $script:KenneySession
        if ($head.Headers['Content-Length']) { $expected = [int64]$head.Headers['Content-Length'] }
    } catch {
        # Kenney 对 HEAD 返回 404，这是已知行为；大小在下载后校验（0 = 不校验大小）。
        $expected = [int64]0
    }
    return @([pscustomobject]@{ rel = $zipName; url = $json.url; expected = $expected; extract = $true; kenney = $true })
}

function Resolve-Direct {
    param($Item)
    $name = $Item.filename
    if (-not $name) { $name = Split-Path -Leaf ([Uri]$Item.url).AbsolutePath }
    $expected = [int64]0
    if ($Item.expectedSize) { $expected = [int64]$Item.expectedSize }
    return @([pscustomobject]@{ rel = $name; url = $Item.url; expected = $expected })
}

function Resolve-ItemFiles {
    param($Item)
    switch ($Item.type) {
        'polyhaven_model'   { return Resolve-PolyHavenModel $Item }
        'polyhaven_hdri'    { return Resolve-PolyHavenHdri $Item }
        'polyhaven_texture' { return Resolve-PolyHavenTexture $Item }
        'ambientcg'         { return Resolve-AmbientCg $Item }
        'kenney'            { return Resolve-Kenney $Item }
        'direct'            { return Resolve-Direct $Item }
        default { throw ('unknown item type: ' + $Item.type) }
    }
}

function Assert-License {
    param($Item)
    $license = [string]$Item.license
    if ([string]::IsNullOrWhiteSpace($license)) { throw ('missing license: ' + $Item.name) }
    if ($license -notmatch '^CC0( 1\.0)?$' -and $license -notmatch '^CC-BY( 3\.0| 4\.0)?$') {
        throw ('license not allowed (CC0/CC-BY only): {0} = {1}' -f $Item.name, $license)
    }
    if ($license -match '^CC-BY' -and [string]::IsNullOrWhiteSpace([string]$Item.author)) {
        throw ('CC-BY requires author attribution: ' + $Item.name)
    }
}

function Invoke-CurlDownload {
    param([string]$Url, [string]$PartPath, [string]$Referer)
    $curlArgs = @('-sS', '-L', '--fail', '--connect-timeout', '30', '--max-time', '3600',
                  '--retry', '2', '--retry-delay', '3', '-C', '-', '-o', $PartPath, '-A', $script:UserAgent)
    if ($Referer) { $curlArgs += @('-e', $Referer) }
    $curlArgs += $Url
    $output = & $script:Curl @curlArgs 2>&1
    $code = $LASTEXITCODE
    return [pscustomobject]@{ code = $code; output = ($output -join ' ') }
}

function Get-RemoteFile {
    param([string]$Url, [string]$Target, [int64]$Expected, [string]$Referer, [switch]$Kenney)
    $dir = Split-Path -Parent $Target
    if (-not (Test-Path $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
    if ((Test-Path $Target) -and -not $Force) {
        $size = (Get-Item $Target).Length
        if ($Expected -le 0 -or $size -eq $Expected) { return }
        Write-Log ("size mismatch, redownload: {0} ({1} != {2})" -f $Target, $size, $Expected) 'WARN'
        Remove-Item $Target -Force
    }
    if (Test-Path $Target) { Remove-Item $Target -Force }
    $part = $Target + '.part'
    if ($Force -and (Test-Path $part)) { Remove-Item $part -Force }

    if ($Expected -gt 0 -and (Test-Path $part)) {
        $have = (Get-Item $part).Length
        if ($have -eq $Expected) {
            Move-Item -Force $part $Target
            return
        }
        if ($have -gt $Expected) { Remove-Item $part -Force }
    }

    for ($attempt = 1; $attempt -le 4; $attempt++) {
        try {
            if ($Kenney) {
                Invoke-WebRequest -Uri $Url -OutFile $part -UseBasicParsing -TimeoutSec 1800 -UserAgent $script:UserAgent -WebSession $script:KenneySession
            } else {
                $result = Invoke-CurlDownload -Url $Url -PartPath $part -Referer $Referer
                if ($result.code -ne 0) {
                    # 33 = server 不支持 Range；416 = 已完整。删掉重下，避免死循环。
                    if ($result.code -eq 33 -or $result.code -eq 416) {
                        if (Test-Path $part) { Remove-Item $part -Force }
                        $result = Invoke-CurlDownload -Url $Url -PartPath $part -Referer $Referer
                    }
                    if ($result.code -ne 0) { throw ('curl exit {0}: {1}' -f $result.code, $result.output) }
                }
            }
            if (-not (Test-Path $part)) { throw 'download produced no file' }
            $size = (Get-Item $part).Length
            if ($Expected -gt 0 -and $size -ne $Expected) {
                throw ('size {0} != expected {1}' -f $size, $Expected)
            }
            Move-Item -Force $part $Target
            return
        } catch {
            $msg = $_.Exception.Message
            Write-Log ("download attempt {0}/4 failed: {1} :: {2}" -f $attempt, $Url, $msg) 'WARN'
            if ($attempt -eq 4) { throw }
            if (Test-Path $part) {
                $have = (Get-Item $part).Length
                if ($Expected -gt 0 -and $have -ge $Expected) { Move-Item -Force $part $Target; return }
                if ($have -eq 0) { Remove-Item $part -Force }
            }
            Start-Sleep -Seconds (3 * $attempt)
        }
    }
}

function Expand-AssetZip {
    param([string]$ZipPath, [string]$AssetDir, [string]$ZipSha)
    if ($SkipExtract) { return $null }
    if (-not (Test-Path $AssetDir)) { New-Item -ItemType Directory -Force -Path $AssetDir | Out-Null }
    $marker = Join-Path $AssetDir '.extracted'
    if ((Test-Path $marker) -and ((Get-Content $marker -Raw).Trim() -eq $ZipSha)) {
        return $AssetDir
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    try {
        Expand-Archive -Path $ZipPath -DestinationPath $AssetDir -Force
    } catch {
        # 部分 zip 的目录项与 Expand-Archive 不兼容，用 .NET 兜底。
        [System.IO.Compression.ZipFile]::ExtractToDirectory($ZipPath, $AssetDir, $true)
    }
    Set-Content -Path $marker -Value $ZipSha -Encoding ASCII
    return $AssetDir
}

function Save-Manifest {
    param($Manifest)
    $Manifest.summary.totalBytes = ($Manifest.assets | ForEach-Object { [int64]$_.size } | Measure-Object -Sum).Sum
    $Manifest.summary.totalGB = [math]::Round($Manifest.summary.totalBytes / 1GB, 3)
    $Manifest.summary.assetCount = $Manifest.assets.Count
    $tmp = $script:ManifestPath + '.tmp'
    ($Manifest | ConvertTo-Json -Depth 10) | Set-Content -Path $tmp -Encoding UTF8
    Move-Item -Force $tmp $script:ManifestPath
}

function Copy-ManifestToRepo {
    if (-not $RepoManifest) { return }
    $repoDir = Split-Path -Parent $RepoManifest
    if (-not (Test-Path $repoDir)) { return }
    Copy-Item -Force $script:ManifestPath $RepoManifest
    Write-Log ("manifest copied to repo: {0}" -f $RepoManifest)
}

# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------
if (-not (Test-Path $OutRoot)) { New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null }
foreach ($category in @('env', 'props', 'materials', 'hdri', 'ui', 'character', 'audio', 'plugins')) {
    $path = Join-Path $OutRoot $category
    if (-not (Test-Path $path)) { New-Item -ItemType Directory -Force -Path $path | Out-Null }
}

$catalog = Get-Content -Path $CatalogPath -Raw -Encoding UTF8 | ConvertFrom-Json
$items = @($catalog.items)
if ($Only) { $items = @($items | Where-Object { $_.name -match $Only }) }
if ($items.Count -eq 0) { throw 'no catalog items selected' }

$manifest = $null
if (Test-Path $script:ManifestPath) {
    try { $manifest = Get-Content -Path $script:ManifestPath -Raw -Encoding UTF8 | ConvertFrom-Json } catch { $manifest = $null }
}
if ($null -eq $manifest) {
    $manifest = [pscustomobject]@{
        version = 1
        root = $OutRoot
        generatedAt = (Get-Date -Format 'yyyy-MM-ddTHH:mm:ssK')
        assets = @()
        summary = [pscustomobject]@{ totalBytes = 0; totalGB = 0; assetCount = 0 }
    }
}
$assets = @($manifest.assets)
$known = @{}
foreach ($asset in $assets) { $known[$asset.name] = $asset }

Write-Log ("catalog={0} items={1} out={2}" -f $CatalogPath, $items.Count, $OutRoot)

foreach ($item in $items) {
    Assert-License $item
    $assetDir = Join-Path (Join-Path $OutRoot $item.category) $item.name
    $previous = $known[$item.name]

    if ($Rehash -and $previous) {
        $ok = $true
        $files = @()
        foreach ($file in $previous.files) {
            $abs = Join-Path $OutRoot $file.path
            if (-not (Test-Path $abs)) { $ok = $false; break }
            $sha = Get-Sha256 $abs
            if ($sha -ne $file.sha256) { Write-Log ("rehash mismatch: {0}" -f $abs) 'WARN'; $ok = $false; break }
            $files += [pscustomobject]@{ path = $file.path; url = $file.url; size = (Get-Item $abs).Length; sha256 = $sha }
        }
        if ($ok) { Write-Log ("rehash OK: {0}" -f $item.name); continue }
    }

    # 已完整 + 大小一致 -> 直接复用（除非 -Force / -Rehash 失败）。
    if ($previous -and -not $Force -and -not $Rehash) {
        $complete = $true
        foreach ($file in $previous.files) {
            $abs = Join-Path $OutRoot $file.path
            if (-not (Test-Path $abs)) { $complete = $false; break }
            if ((Get-Item $abs).Length -ne [int64]$file.size) { $complete = $false; break }
        }
        if ($complete) {
            Write-Log ("skip (cached): {0} [{1}] {2:N1} MB" -f $item.name, $item.license, ($previous.size / 1MB))
            continue
        }
    }

    Write-Log ("fetch [{0}] {1} ({2})" -f $item.category, $item.name, $item.type)
    try {
        $resolved = @(Resolve-ItemFiles $item)
        $fileEntries = @()
        $total = [int64]0
        $extractZip = $null
        $extractSha = ''
        foreach ($file in $resolved) {
            $relPath = ($item.category + '/' + $item.name + '/' + ($file.rel -replace '\\', '/'))
            $target = Join-Path $OutRoot ($relPath -replace '/', '\')
            Get-RemoteFile -Url $file.url -Target $target -Expected ([int64]$file.expected) -Referer $item.sourcePage -Kenney:($item.type -eq 'kenney')
            $size = (Get-Item $target).Length
            $sha = Get-Sha256 $target
            $total += $size
            $fileEntries += [pscustomobject]@{ path = $relPath; url = $file.url; size = $size; sha256 = $sha }
            Write-Log ("  ok {0} {1:N2} MB sha=%{2}" -f $relPath, ($size / 1MB), $sha.Substring(0, 12))
            if ($file.extract) { $extractZip = $target; $extractSha = $sha }
        }

        $entry = [pscustomobject]@{
            name = $item.name
            category = $item.category
            license = $item.license
            author = $item.author
            sourcePage = $item.sourcePage
            type = $item.type
            size = $total
            sha256 = (Get-Fingerprint $fileEntries)
            downloadedAt = (Get-Date -Format 'yyyy-MM-ddTHH:mm:ssK')
            files = $fileEntries
        }
        if ($extractZip) {
            $entry | Add-Member -NotePropertyName extractDir -NotePropertyValue (Expand-AssetZip -ZipPath $extractZip -AssetDir $assetDir -ZipSha $extractSha)
        }
        $assets = @($assets | Where-Object { $_.name -ne $item.name })
        $assets += $entry
        $known[$item.name] = $entry
        $manifest.assets = $assets
        Save-Manifest $manifest
    } catch {
        $msg = ('{0}: {1}' -f $item.name, $_.Exception.Message)
        $script:Failures += $msg
        Write-Log ("FAILED {0}" -f $msg) 'ERROR'
    }
}

$manifest.generatedAt = (Get-Date -Format 'yyyy-MM-ddTHH:mm:ssK')
$manifest.assets = $assets
Save-Manifest $manifest
Copy-ManifestToRepo

$summary = $manifest.summary
Write-Log ("done: assets={0} total={1:N2} GB" -f $summary.assetCount, $summary.totalGB)
Write-Log ("by category: " + (($assets | Group-Object category | ForEach-Object { '{0}={1}' -f $_.Name, $_.Count }) -join ', '))
if ($summary.totalGB -gt $MaxTotalGB) {
    Write-Log ("total size {0:N2} GB exceeds cap {1} GB" -f $summary.totalGB, $MaxTotalGB) 'WARN'
}
if ($script:Failures.Count -gt 0) {
    Write-Log ("FAILURES ({0}):`n  {1}" -f $script:Failures.Count, ($script:Failures -join "`n  ")) 'ERROR'
    exit 1
}
exit 0
