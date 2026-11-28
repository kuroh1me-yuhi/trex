# S41b 终末地风格机器：批量构建 / 校验 / 预览（PowerShell 5.1）
# 用法： powershell -ExecutionPolicy Bypass -File run_all.ps1 [-Ids furnace,assembler] [-Variant t2]
param(
    [string[]]$Ids = @("miner","furnace","assembler","crusher","foundry","chemical_plant","storage_tank","generator"),
    [string]$Variant = "",
    [string]$Out = "E:\gameset\Art\MachineDesigns\endfield",
    [switch]$SkipRender
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$blender = "E:\Tools\blender\blender.exe"
$py = "C:\Users\user\.dsh\dsh-runtimes\dsh-next-primary-runtime\dependencies\python\python.exe"
New-Item -ItemType Directory -Force -Path $Out, (Join-Path $Out "_stats") | Out-Null

Write-Host "== atlas"
& $py (Join-Path $here "build_atlas.py") | Out-Null

foreach ($id in $Ids) {
    Write-Host "== build $id $Variant"
    if ($Variant) {
        & $blender --background --factory-startup --python (Join-Path $here "build_machine.py") -- --id $id --out $Out --variant $Variant 2>&1 | Select-String -Pattern "HEADLESS_STAT|Traceback|Error" | ForEach-Object { $_.Line }
    } else {
        & $blender --background --factory-startup --python (Join-Path $here "build_machine.py") -- --id $id --out $Out 2>&1 | Select-String -Pattern "HEADLESS_STAT|Traceback|Error" | ForEach-Object { $_.Line }
    }
    if ($LASTEXITCODE -ne 0) { throw "build failed: $id" }
}

Write-Host "== verify (independent re-import)"
& $blender --background --factory-startup --python (Join-Path $here "verify_glb.py") -- --dir $Out --out (Join-Path $Out "_stats\verify.json") 2>&1 | Select-String -Pattern "HEADLESS_VERIFY|Traceback|Error" | ForEach-Object { $_.Line }

if (-not $SkipRender) {
    foreach ($id in $Ids) {
        $suffix = ""
        if ($Variant -eq "t2") { $suffix = "_2" }
        $glb = Join-Path $Out ("SM_" + $id + $suffix + "_LOD0.glb")
        $png = Join-Path $Out ("SM_" + $id + $suffix + "_preview.png")
        Write-Host "== render $id$suffix"
        & $blender --background --factory-startup --python (Join-Path $here "render_preview.py") -- --glb $glb --png $png 2>&1 | Select-String -Pattern "HEADLESS_RENDER|Traceback|Error" | ForEach-Object { $_.Line }
    }
}
Write-Host "== done"
