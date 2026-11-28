# world - S34 HD materials: download Poly Haven 8K JPG maps (CC0) + ambientCG Metal009 8K.
# Idempotent: existing files with the expected size are skipped. curl -C - resumes partial files.
# Sources land in G:\ResourceLibrary\materials\hd\<asset>\ (never on E:).

param(
    [switch]$SkipAmbientCG
)

$ErrorActionPreference = 'Stop'
$Root = 'G:\ResourceLibrary\materials\hd'
$LogDir = 'E:\gameset\build\s34'
New-Item -ItemType Directory -Force -Path $Root, $LogDir | Out-Null
$Log = Join-Path $LogDir 'fetch_hd.log'

function Write-Log([string]$msg) {
    $line = '[{0}] {1}' -f (Get-Date -Format 'HH:mm:ss'), $msg
    Add-Content -Path $Log -Value $line -Encoding UTF8
    Write-Host $line
}

Write-Log 'S34 HD fetch start'
$plan = Get-Content (Join-Path $LogDir 'download_plan.json') -Raw | ConvertFrom-Json
foreach ($item in $plan) {
    $dir = Join-Path $Root $item.id
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $out = Join-Path $dir $item.name
    if ((Test-Path $out) -and ((Get-Item $out).Length -ge [int64]($item.size * 0.98))) {
        Write-Log ("SKIP {0} ({1:N1} MB present)" -f $item.name, ((Get-Item $out).Length / 1MB))
        continue
    }
    Write-Log ("GET  {0} ({1:N1} MB)" -f $item.name, ($item.size / 1MB))
    & curl.exe -L --fail --retry 5 --retry-delay 3 -C - --silent --show-error -o $out $item.url
    if ($LASTEXITCODE -ne 0) { Write-Log ("FAIL {0} curl={1}" -f $item.name, $LASTEXITCODE); continue }
    $got = (Get-Item $out).Length
    Write-Log ("DONE {0} {1:N1} MB" -f $item.name, ($got / 1MB))
}

if (-not $SkipAmbientCG) {
    $acgDir = Join-Path $Root 'acg_Metal009_8k'
    New-Item -ItemType Directory -Force -Path $acgDir | Out-Null
    $zip = Join-Path $acgDir 'Metal009_8K-JPG.zip'
    if (-not ((Test-Path $zip) -and ((Get-Item $zip).Length -gt 200MB))) {
        Write-Log 'GET  Metal009_8K-JPG.zip (ambientCG, CC0, brushed steel)'
        & curl.exe -L --fail --retry 5 --retry-delay 3 -C - --silent --show-error -o $zip 'https://ambientcg.com/get?file=Metal009_8K-JPG.zip'
        if ($LASTEXITCODE -ne 0) { Write-Log ("FAIL Metal009 curl={0}" -f $LASTEXITCODE) }
    } else {
        Write-Log 'SKIP Metal009_8K-JPG.zip (present)'
    }
    if ((Test-Path $zip) -and ((Get-Item $zip).Length -gt 200MB) -and -not (Test-Path (Join-Path $acgDir '.extracted'))) {
        Write-Log 'EXTRACT Metal009_8K-JPG.zip'
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [System.IO.Compression.ZipFile]::ExtractToDirectory($zip, $acgDir)
        New-Item -ItemType File -Force -Path (Join-Path $acgDir '.extracted') | Out-Null
        Write-Log 'DONE Metal009 extracted'
    }
}

$total = (Get-ChildItem $Root -Recurse -File | Measure-Object Length -Sum).Sum
Write-Log ("S34 HD fetch end; G: hd total {0:N1} MB; G free {1:N1} GB" -f ($total / 1MB), ((Get-PSDrive G).Free / 1GB))
