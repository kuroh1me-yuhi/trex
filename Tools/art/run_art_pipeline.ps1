# world - production art staging pipeline.
#
# One command rebuilds:
#   1. shared 2K PBR trim sheet + detail atlas (12 PNG maps);
#   2. 30 machines, 10 resource nodes, 8 biome props and 6 enemy blockouts;
#   3. one FBX per asset with LODs, UCX collision, atlas UVs and PBR materials;
#   4. ArtStaging/manifest.json and ArtStaging/Textures/manifest.json;
#   5. a strict count / triangle / texture / collision / UV self-check.
#
# This pipeline intentionally writes only under ArtStaging/. It does not import
# Content/, Source/, Data/ or Config/; those remain owned by the game pipeline.
#
# Examples:
#   pwsh -NoProfile -File Tools/art/run_art_pipeline.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/art/run_art_pipeline.ps1
#   pwsh -NoProfile -File Tools/art/run_art_pipeline.ps1 -SkipTextures

param(
    [string]$BlenderExe = "F:\tools\Blender\blender-4.5.9-windows-x64\blender.exe",
    [string]$ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path,
    [int]$TextureSize = 2048,
    [int]$Samples = 4,
    [switch]$SkipTextures,
    [switch]$SkipAssets,
    [switch]$SkipValidation
)

$ErrorActionPreference = "Stop"
$script:Failures = New-Object System.Collections.Generic.List[string]
$started = Get-Date

$StagingRoot = Join-Path $ProjectRoot "ArtStaging"
$TextureDir = Join-Path $StagingRoot "Textures"
$LogDir = Join-Path $StagingRoot "logs"
$AssetManifest = Join-Path $StagingRoot "manifest.json"
$TextureManifest = Join-Path $TextureDir "manifest.json"
$TextureScript = Join-Path $PSScriptRoot "blender\gen_textures.py"
$AssetScript = Join-Path $PSScriptRoot "blender\gen_assets.py"
$VerifyScript = Join-Path $PSScriptRoot "verify_art_staging.ps1"
$SourceData = Join-Path $ProjectRoot "Data\machines.json"

New-Item -ItemType Directory -Force -Path $StagingRoot, $TextureDir, $LogDir | Out-Null

function Step([string]$Text) {
    Write-Host ""
    Write-Host "=== $Text ===" -ForegroundColor Cyan
}

function Check([string]$Message, [bool]$Condition) {
    if ($Condition) {
        Write-Host "  ok   $Message" -ForegroundColor Green
    } else {
        Write-Host "  FAIL $Message" -ForegroundColor Red
        $script:Failures.Add($Message)
    }
}

function Run-BlenderStage([string]$Label, [string]$PythonScript, [string[]]$Arguments, [string]$LogName) {
    $logPath = Join-Path $LogDir $LogName
    $argv = @("-b", "-P", $PythonScript, "--") + $Arguments
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $output = & $BlenderExe @argv 2>&1
    $code = $LASTEXITCODE
    $ErrorActionPreference = $previous
    $output | Out-File -LiteralPath $logPath -Encoding utf8

    # Keep the console output useful while preserving the full Blender log on disk.
    $patterns = "^(BAKE_TEXTURE|GEN_TEXTURE|GEN_ASSET|GEN_ASSETS_OK|GEN_TEXTURES_OK|" +
                "FBX export starting|export finished|Error|Traceback|Warning)"
    $output |
        ForEach-Object { $_.ToString() } |
        Where-Object { $_ -match $patterns } |
        ForEach-Object { Write-Host "  $_" }
    Write-Host "  blender $Label exit=$code log=$logPath"
    return $code
}

function Remove-StageFbx([string]$Directory) {
    if (Test-Path -LiteralPath $Directory) {
        Get-ChildItem -LiteralPath $Directory -Filter "*.fbx" -File | Remove-Item -Force
    }
}

Step "0. toolchain and output contract"
Check "Blender exists: $BlenderExe" (Test-Path -LiteralPath $BlenderExe)
Check "texture generator exists" (Test-Path -LiteralPath $TextureScript)
Check "asset generator exists" (Test-Path -LiteralPath $AssetScript)
Check "self-check script exists" (Test-Path -LiteralPath $VerifyScript)
Check "source machine data readable" (Test-Path -LiteralPath $SourceData)
if ($script:Failures.Count -gt 0) {
    Write-Host ("ART STAGING PIPELINE: FAIL ({0} toolchain check(s))" -f $script:Failures.Count) -ForegroundColor Red
    exit 1
}
$blenderVersion = (& $BlenderExe --version | Select-Object -First 1)
Write-Host "  blender : $BlenderExe ($blenderVersion)"
Write-Host "  staging : $StagingRoot"

if (-not $SkipTextures) {
    Step "1. bake shared PBR atlases"
    Get-ChildItem -LiteralPath $TextureDir -Filter "*.png" -File -ErrorAction SilentlyContinue |
        Remove-Item -Force
    $textureCode = Run-BlenderStage "textures" $TextureScript @(
        "--out", $TextureDir,
        "--manifest", $TextureManifest,
        "--size", $TextureSize.ToString(),
        "--samples", $Samples.ToString()
    ) "gen_textures.log"
    Check "texture Blender exit = 0 (got $textureCode)" ($textureCode -eq 0)
    $pngCount = @(Get-ChildItem -LiteralPath $TextureDir -Filter "*.png" -File -ErrorAction SilentlyContinue).Count
    Check "texture PNG count = 12 (got $pngCount)" ($pngCount -eq 12)
    Check "texture manifest written" (Test-Path -LiteralPath $TextureManifest)
    if (Test-Path -LiteralPath $TextureManifest) {
        $tm = Get-Content -LiteralPath $TextureManifest -Raw | ConvertFrom-Json
        Check "texture manifest maps = 12 (got $($tm.totals.maps))" ($tm.totals.maps -eq 12)
        Check "texture manifest resolution = $TextureSize (got $($tm.resolution[0]))" `
            ($tm.resolution[0] -eq $TextureSize -and $tm.resolution[1] -eq $TextureSize)
    }
}

if (-not $SkipAssets) {
    Step "2. build machines, nodes, props and enemies"
    foreach ($category in @("Machines", "Nodes", "Props", "Enemies")) {
        Remove-StageFbx (Join-Path $StagingRoot $category)
        New-Item -ItemType Directory -Force -Path (Join-Path $StagingRoot $category) | Out-Null
    }
    $assetCode = Run-BlenderStage "assets" $AssetScript @(
        "--out", $StagingRoot,
        "--textures", $TextureDir,
        "--manifest", $AssetManifest,
        "--source-data", $SourceData
    ) "gen_assets.log"
    Check "asset Blender exit = 0 (got $assetCode)" ($assetCode -eq 0)
    Check "asset manifest written" (Test-Path -LiteralPath $AssetManifest)
    if (Test-Path -LiteralPath $AssetManifest) {
        $manifest = Get-Content -LiteralPath $AssetManifest -Raw | ConvertFrom-Json
        Check "manifest machines = 30 (got $($manifest.totals.machines))" ($manifest.totals.machines -eq 30)
        Check "manifest nodes = 10 (got $($manifest.totals.nodes))" ($manifest.totals.nodes -eq 10)
        Check "manifest props = 8 (got $($manifest.totals.props))" ($manifest.totals.props -eq 8)
        Check "manifest enemies = 6 (got $($manifest.totals.enemies))" ($manifest.totals.enemies -eq 6)
        Check "manifest texture maps = 12 (got $(@($manifest.textures).Count))" (@($manifest.textures).Count -eq 12)
    }
}

if (-not $SkipValidation) {
    Step "3. independent self-check"
    $verifyLog = Join-Path $LogDir "verify_art_staging.log"
    $verifyOutput = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $VerifyScript `
        -ProjectRoot $ProjectRoot 2>&1
    $verifyCode = $LASTEXITCODE
    $verifyOutput | Tee-Object -FilePath $verifyLog | ForEach-Object { Write-Host $_ }
    Check "self-check exit = 0 (got $verifyCode)" ($verifyCode -eq 0)
    Check "self-check says PASS" (($verifyOutput -join "`n") -match "VERIFY_ART_STAGING: PASS")
}

$elapsed = (Get-Date) - $started
Write-Host ""
if ($script:Failures.Count -gt 0) {
    Write-Host ("ART STAGING PIPELINE: FAIL ({0} check(s) failed, {1:n1}s)" -f `
        $script:Failures.Count, $elapsed.TotalSeconds) -ForegroundColor Red
    $script:Failures | ForEach-Object { Write-Host "  - $_" -ForegroundColor Red }
    exit 1
}
Write-Host ("ART STAGING PIPELINE: PASS ({0:n1}s)" -f $elapsed.TotalSeconds) -ForegroundColor Green
Write-Host "  manifest : $AssetManifest"
Write-Host "  textures : $TextureDir"
Write-Host "  logs     : $LogDir"
exit 0
