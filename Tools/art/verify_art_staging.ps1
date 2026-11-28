param(
    [string]$ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
)

$ErrorActionPreference = "Stop"
$StagingRoot = Join-Path $ProjectRoot "ArtStaging"
$ManifestPath = Join-Path $StagingRoot "manifest.json"
$TextureManifestPath = Join-Path $StagingRoot "Textures\manifest.json"
$Expected = [ordered]@{
    Machines = 30
    Nodes = 10
    Props = 8
    Enemies = 6
}
$RequiredMachines = @(
    "miner", "furnace", "assembler", "crusher", "foundry", "chemical_plant",
    "belt_t1", "belt_t2", "belt_t3", "inserter", "generator", "power_pole",
    "storage_tank", "chest", "lab", "gun_turret", "wall", "splitter", "merger",
    "refinery", "chemical_plant_2", "assembler_2", "furnace_2", "crusher_2",
    "storage_tank_2", "train_loader", "mega_miner", "mega_lab", "power_tower", "reactor"
)
$RequiredTextures = @(
    "T_TrimSheet_BaseColor.png", "T_TrimSheet_Normal.png", "T_TrimSheet_Roughness.png",
    "T_TrimSheet_Metallic.png", "T_TrimSheet_AO.png", "T_TrimSheet_Emissive.png",
    "T_DetailAtlas_BaseColor.png", "T_DetailAtlas_Normal.png", "T_DetailAtlas_Roughness.png",
    "T_DetailAtlas_Metallic.png", "T_DetailAtlas_AO.png", "T_DetailAtlas_Emissive.png"
)
$Failures = New-Object System.Collections.Generic.List[string]
$Checks = 0

function Check([string]$Message, [bool]$Condition) {
    $script:Checks++
    if ($Condition) {
        Write-Host "  ok   $Message" -ForegroundColor Green
    } else {
        Write-Host "  FAIL $Message" -ForegroundColor Red
        $script:Failures.Add($Message)
    }
}

function Get-PngDimensions([string]$Path) {
    $stream = [System.IO.File]::OpenRead($Path)
    try {
        $header = New-Object byte[] 24
        [void]$stream.Read($header, 0, 24)
    } finally {
        $stream.Dispose()
    }
    $signature = @(137, 80, 78, 71, 13, 10, 26, 10)
    for ($i = 0; $i -lt $signature.Count; $i++) {
        if ($header[$i] -ne $signature[$i]) { return $null }
    }
    $width = ([int64]$header[16] -shl 24) -bor ([int64]$header[17] -shl 16) -bor
             ([int64]$header[18] -shl 8) -bor [int64]$header[19]
    $height = ([int64]$header[20] -shl 24) -bor ([int64]$header[21] -shl 16) -bor
              ([int64]$header[22] -shl 8) -bor [int64]$header[23]
    return @($width, $height)
}

Write-Host ""
Write-Host "=== ART STAGING SELF-CHECK ===" -ForegroundColor Cyan
Check "root manifest exists" (Test-Path -LiteralPath $ManifestPath)
Check "texture manifest exists" (Test-Path -LiteralPath $TextureManifestPath)
if (-not (Test-Path -LiteralPath $ManifestPath)) {
    Write-Host ""
    Write-Host "VERIFY_ART_STAGING: FAIL (manifest missing)" -ForegroundColor Red
    exit 1
}

$manifest = Get-Content -LiteralPath $ManifestPath -Raw | ConvertFrom-Json
$items = @($manifest.items)
Check "manifest has 54 asset records (got $($items.Count))" ($items.Count -eq 54)
Check "manifest schema is 2 (got $($manifest.schemaVersion))" ($manifest.schemaVersion -eq 2)

foreach ($category in $Expected.Keys) {
    $recorded = @($items | Where-Object { $_.category -eq $category })
    Check "$category manifest count = $($Expected[$category]) (got $($recorded.Count))" `
        ($recorded.Count -eq $Expected[$category])
    $dir = Join-Path $StagingRoot $category
    $fbxCount = if (Test-Path -LiteralPath $dir) {
        @(Get-ChildItem -LiteralPath $dir -Filter "*.fbx" -File).Count
    } else { 0 }
    Check "$category FBX count = $($Expected[$category]) (got $fbxCount)" `
        ($fbxCount -eq $Expected[$category])
}

$machineItems = @($items | Where-Object { $_.category -eq "Machines" })
$machineIds = @($machineItems | ForEach-Object { $_.id } | Sort-Object -Unique)
$missingMachines = @($RequiredMachines | Where-Object { $_ -notin $machineIds })
$duplicateNames = @($items | Group-Object name | Where-Object { $_.Count -gt 1 } | ForEach-Object { $_.Name })
Check "all 30 required machine IDs present (missing: $($missingMachines.Count))" `
    ($missingMachines.Count -eq 0)
Check "asset names are unique" ($duplicateNames.Count -eq 0)
Check "manifest totals.assets = 54 (got $($manifest.totals.assets))" ($manifest.totals.assets -eq 54)
$kindById = @{}
foreach ($machine in $machineItems) { $kindById[$machine.id] = $machine.kind }
Check "source kind mapping preserved (furnace=smelter)" ($kindById["furnace"] -eq "smelter")
Check "source kind mapping preserved (chemical_plant=chemical)" `
    ($kindById["chemical_plant"] -eq "chemical")
Check "source kind mapping preserved (gun_turret=turret)" ($kindById["gun_turret"] -eq "turret")

$triBad = 0
$ratioBad = 0
$collisionBad = 0
$uvBad = 0
$fileBad = 0
$featureBad = 0
$missingFields = 0
$atlasBad = 0
foreach ($machine in $machineItems) {
    $lod0 = [int]$machine.lod0.tris
    $lod1 = [int]$machine.lod1.tris
    $ratio = if ($lod0 -gt 0) { [double]$lod1 / [double]$lod0 } else { 0.0 }
    if ($lod0 -lt 8000 -or $lod0 -gt 20000) { $triBad++ }
    if ($ratio -lt 0.15 -or $ratio -gt 0.25) { $ratioBad++ }
    if ($machine.collision.hulls -lt 1 -or @($machine.collision.names).Count -lt 1) { $collisionBad++ }
    if (-not $machine.uv.lod0.non_overlapping -or -not $machine.uv.lod1.non_overlapping) { $uvBad++ }
    $fbxPath = Join-Path $StagingRoot $machine.file
    if (-not (Test-Path -LiteralPath $fbxPath) -or (Get-Item -LiteralPath $fbxPath).Length -lt 1024) {
        $fileBad++
    }
    $features = @($machine.features) -join " "
    foreach ($token in @("panel", "pipe", "cable", "fin", "door", "indicator", "light bar", "nameplate")) {
        if ($features -notmatch [regex]::Escape($token)) {
            $featureBad++
            break
        }
    }
    if ($null -eq $machine.name -or $null -eq $machine.tri -or
        $null -eq $machine.textures -or $null -eq $machine.collision) {
        $missingFields++
    }
    if ($machine.lod0.texture_atlas -ne "trim" -or $machine.lod1.texture_atlas -ne "trim") {
        $atlasBad++
    }
}
Check "all machine LOD0 in 8000..20000 (bad: $triBad)" ($triBad -eq 0)
Check "all machine LOD1 ratios in 15..25% (bad: $ratioBad)" ($ratioBad -eq 0)
Check "all machines have collision (bad: $collisionBad)" ($collisionBad -eq 0)
Check "all machine UV0/UV1 sets are non-overlapping (bad: $uvBad)" ($uvBad -eq 0)
Check "all machine FBX files exist and are non-empty (bad: $fileBad)" ($fileBad -eq 0)
Check "all machines declare required detail features (bad: $featureBad)" ($featureBad -eq 0)
Check "all machines include name/tri/texture/collision fields (bad: $missingFields)" ($missingFields -eq 0)
Check "machine LOD0 and LOD1 both use shared trim sheet (bad: $atlasBad)" ($atlasBad -eq 0)

$textureDir = Join-Path $StagingRoot "Textures"
$actualTextures = if (Test-Path -LiteralPath $textureDir) {
    @(Get-ChildItem -LiteralPath $textureDir -Filter "*.png" -File | Select-Object -ExpandProperty Name | Sort-Object)
} else { @() }
$expectedTexturesSorted = @($RequiredTextures | Sort-Object)
$missingTextures = @($expectedTexturesSorted | Where-Object { $_ -notin $actualTextures })
Check "12 required PBR PNGs present (got $($actualTextures.Count), missing $($missingTextures.Count))" `
    ($actualTextures.Count -eq 12 -and $missingTextures.Count -eq 0)

$badTextureDimensions = 0
$badTextureFiles = 0
foreach ($name in $RequiredTextures) {
    $path = Join-Path $textureDir $name
    if (-not (Test-Path -LiteralPath $path)) {
        $badTextureFiles++
        continue
    }
    $dimensions = Get-PngDimensions $path
    if ($null -eq $dimensions -or $dimensions[0] -ne 2048 -or $dimensions[1] -ne 2048) {
        $badTextureDimensions++
    }
}
Check "all PBR PNGs are valid 2048x2048 (bad: $badTextureDimensions)" ($badTextureDimensions -eq 0)
Check "all required texture files readable (bad: $badTextureFiles)" ($badTextureFiles -eq 0)

$textureManifest = Get-Content -LiteralPath $TextureManifestPath -Raw | ConvertFrom-Json
Check "texture manifest maps = 12 (got $($textureManifest.totals.maps))" `
    ($textureManifest.totals.maps -eq 12)
Check "root manifest texture records = 12 (got $(@($manifest.textures).Count))" `
    (@($manifest.textures).Count -eq 12)

$totalLod0 = [int64]$manifest.totals.lod0Tris
$totalLod1 = [int64]$manifest.totals.lod1Tris
$totalMachineLod0 = [int64]$manifest.totals.machineLod0Tris
$totalMachineLod1 = [int64]$manifest.totals.machineLod1Tris
Write-Host ""
Write-Host ("  info assets={0} machines={1}/{2}/{3} hulls={4}" -f `
    $manifest.totals.assets, $manifest.totals.machines, $manifest.totals.nodes,
    ($manifest.totals.props + $manifest.totals.enemies), $manifest.totals.collisionHulls)
Write-Host ("  info machine tris LOD0={0} LOD1={1}" -f $totalMachineLod0, $totalMachineLod1)
Write-Host ("  info all-asset LOD tris LOD0={0} LOD1={1} total={2}" -f `
    $totalLod0, $totalLod1, ($totalLod0 + $totalLod1))
Write-Host ("  info textures=12 (2 x 2K PBR sets) checks={0}" -f $Checks)

Write-Host ""
if ($Failures.Count -gt 0) {
    Write-Host ("VERIFY_ART_STAGING: FAIL ({0}/{1} checks failed)" -f $Failures.Count, $Checks) -ForegroundColor Red
    $Failures | ForEach-Object { Write-Host "  - $_" -ForegroundColor Red }
    exit 1
}
Write-Host ("VERIFY_ART_STAGING: PASS ({0} checks)" -f $Checks) -ForegroundColor Green
exit 0
