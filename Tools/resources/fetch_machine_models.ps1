# 下载 Poly Haven CC0 工业/机器类模型（gltf 2k + 贴图）到 E:\ResourceLibrary\machines\<id>\
# 用法: pwsh -File fetch_machine_models.ps1 [-Ids a,b,c]
param([string[]]$Ids = @(
  'modular_pipes','modular_industrial_pipes_01','modular_pipes_plastic_01',
  'overhead_crane','modular_factory_facade','portable_generator',
  'propane_tank','small_lpg_tank','industrial_storage_cart',
  'industrial_pastic_container','hanging_industrial_lamp','industrial_wall_lamp',
  'barrel_03','plastic_crate_01','wooden_crate_02','industrial_microscope'
))
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = 'E:\ResourceLibrary\machines'
New-Item -ItemType Directory -Force -Path $root | Out-Null

function Save-File($url, $dest) {
  $dir = Split-Path $dest -Parent
  New-Item -ItemType Directory -Force -Path $dir | Out-Null
  if (Test-Path $dest) { return $true }
  try {
    Invoke-WebRequest -Uri $url -OutFile $dest -UseBasicParsing -TimeoutSec 300
    return $true
  } catch {
    Write-Warning "FAIL $url -> $($_.Exception.Message)"
    return $false
  }
}

$manifest = @()
foreach ($id in $Ids) {
  $out = Join-Path $root $id
  New-Item -ItemType Directory -Force -Path $out | Out-Null
  try {
    $files = Invoke-RestMethod "https://api.polyhaven.com/files/$id" -TimeoutSec 60
  } catch {
    Write-Warning "no files api for $id"
    continue
  }
  $entry = $files.gltf.'2k'.gltf
  if (-not $entry) { Write-Warning "no gltf 2k for $id"; continue }
  $ok = Save-File $entry.url (Join-Path $out (Split-Path $entry.url -Leaf))
  foreach ($k in $entry.include.PSObject.Properties.Name) {
    $rel = $k -replace '/', '\'
    Save-File $entry.include.$k.url (Join-Path $out $rel) | Out-Null
  }
  $manifest += [pscustomobject]@{
    id = $id
    category = 'machine'
    type = 'polyhaven_model'
    res = '2k'
    license = 'CC0'
    author = 'Poly Haven'
    sourcePage = "https://polyhaven.com/a/$id"
    file = (Split-Path $entry.url -Leaf)
    bytes = $entry.size
    ok = $ok
    downloadedAt = (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')
  }
  $manifest | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $root 'manifest.json') -Encoding UTF8
  Write-Host ("DONE {0} {1}" -f $id, $(if ($ok) { 'ok' } else { 'partial' }))
}
Write-Host ("TOTAL {0} models" -f $manifest.Count)
