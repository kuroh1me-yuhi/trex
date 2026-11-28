# world - Development 包：build World(Win64) -> selfcheck 预检 -> BuildCookRun(cook/stage/pak/archive)
#
# 背景：
#   - S43 删掉试玩场景时把旧的 make-playtest-package.ps1 一起删了，本脚本是面向
#     当前「开始界面 + 种子随机世界」状态的替代版本（Development，Win64）。
#   - 本机 UBA 在 UAT 里会崩（10 GB pagefile），所以先自己用 -NoUBA 编 World，
#     再让 UAT 只做 cook/stage/pak/archive（不带 -build）。
#   - 打包前必须过 world.selfcheck（8/8）：坏构建不进包。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File Tools\make-package.ps1
#   ... -SkipBuild      跳过 World 编译（已有 World.exe 时）
#   ... -SkipCook       只做编译 + 预检，不出包
#   ... -KeepOld        保留上一次 dist\Windows（默认挪到 Saved\Backup）
#
# 退出码：0 = 包就绪；1 = 失败。

param(
    [string]$EngineRoot = "D:\ue\UE_5.8",
    [string]$ProjectRoot = (Split-Path -Parent $PSScriptRoot),
    [string]$ArchiveDir = "",
    [switch]$SkipBuild,
    [switch]$SkipCook,
    [switch]$KeepOld
)

$ErrorActionPreference = "Stop"

if (-not $ArchiveDir) { $ArchiveDir = Join-Path $ProjectRoot "dist" }

$ProjectFile = Join-Path $ProjectRoot "World.uproject"
$BuildBat = Join-Path $EngineRoot "Engine\Build\BatchFiles\Build.bat"
$RunUAT = Join-Path $EngineRoot "Engine\Build\BatchFiles\RunUAT.bat"
$EditorCmd = Join-Path $EngineRoot "Engine\Binaries\Win64\UnrealEditor-Cmd.exe"
$WorldExe = Join-Path $ProjectRoot "Binaries\Win64\World.exe"
$LogDir = Join-Path $ProjectRoot "build\s44pkg"
$WinDir = Join-Path $ArchiveDir "Windows"
$PkgDir = Join-Path $WinDir "World"

New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
New-Item -ItemType Directory -Force -Path $ArchiveDir | Out-Null

function Fail([string]$Message) {
    Write-Host ""
    Write-Host "PACKAGE FAIL: $Message" -ForegroundColor Red
    exit 1
}
function Write-Utf8Bom([string]$Path, [string]$Text) {
    [System.IO.File]::WriteAllText($Path, $Text, (New-Object System.Text.UTF8Encoding $true))
}

foreach ($p in @($ProjectFile, $BuildBat, $RunUAT, $EditorCmd)) {
    if (-not (Test-Path $p)) { Fail "missing $p" }
}

# ---------------------------------------------------------------------------
# 0. 上一次的包挪到备份（默认不删，便于回滚）
# ---------------------------------------------------------------------------
if ((Test-Path $WinDir) -and (-not $KeepOld)) {
    $Stamp = Get-Date -Format "yyyyMMdd-HHmmss"
    $OldDir = Join-Path $ProjectRoot ("Saved\Backup\dist-windows-" + $Stamp)
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OldDir) | Out-Null
    Write-Host "== move previous package: $WinDir -> $OldDir =="
    Move-Item -Path $WinDir -Destination $OldDir
}

# ---------------------------------------------------------------------------
# 1. 编 World（Game target，-NoUBA）
# ---------------------------------------------------------------------------
if (-not $SkipBuild) {
    Write-Host "== Build World Win64 Development (-NoUBA) =="
    $buildLog = Join-Path $LogDir "world-build.log"
    & $BuildBat World Win64 Development "-Project=$ProjectFile" -WaitMutex -NoUBA 2>&1 |
        Tee-Object -FilePath $buildLog
    if ($LASTEXITCODE -ne 0) { Fail "World build failed (exit=$LASTEXITCODE, log=$buildLog)" }
    Write-Host "World build: OK ($buildLog)"
} else {
    Write-Host "== Build skipped (-SkipBuild) =="
}
if (-not (Test-Path $WorldExe)) { Fail "missing $WorldExe" }

# ---------------------------------------------------------------------------
# 2. 预检：world.selfcheck 必须 8/8（直接进游戏，-nomenu）
# ---------------------------------------------------------------------------
$checkLog = Join-Path $LogDir "selfcheck.log"
Write-Host "== preflight: world.selfcheck (headless, -nomenu) =="
$checkArgs = @(
    $ProjectFile,
    "/Game/Maps/L_Boot",
    "-game",
    "-nullrhi",
    "-nomenu",
    "-unattended",
    "-nosplash",
    "-nosound",
    "-log",
    "-abslog=$checkLog",
    "-ExecCmds=world.selfcheck 1"
)
& $EditorCmd @checkArgs 2>&1 | Out-Null
$checkText = if (Test-Path $checkLog) { Get-Content $checkLog -Raw } else { "" }
if ($checkText -notmatch 'SELFCHECK: PASS \(8/8\)') {
    Fail "world.selfcheck did not pass 8/8 (log=$checkLog); refusing to cook"
}
Write-Host "world.selfcheck: PASS (8/8)"

if ($SkipCook) {
    Write-Host "== Cook skipped (-SkipCook) =="
    exit 0
}

# ---------------------------------------------------------------------------
# 3. Cook + stage + pak + archive
# ---------------------------------------------------------------------------
Write-Host "== BuildCookRun (cook/stage/pak/archive) =="
$cookLog = Join-Path $LogDir "cook.log"
$uatArgs = @(
    "BuildCookRun",
    "-project=$ProjectFile",
    "-platform=Win64",
    "-clientconfig=Development",
    "-cook",
    "-stage",
    "-pak",
    "-archive",
    "-archivedirectory=$ArchiveDir",
    "-map=/Game/Maps/L_Boot",
    "-nodebuginfo",
    "-nop4",
    "-utf8output",
    "-unattended"
)
& $RunUAT @uatArgs 2>&1 | Tee-Object -FilePath $cookLog
if ($LASTEXITCODE -ne 0) { Fail "BuildCookRun failed (exit=$LASTEXITCODE, log=$cookLog)" }
if (-not (Test-Path (Join-Path $WinDir "World.exe"))) { Fail "missing $WinDir\World.exe after BuildCookRun" }
Write-Host "BuildCookRun: OK ($cookLog)"

# ---------------------------------------------------------------------------
# 4. 松文件：C++ 侧按路径读的清单（.txt 不是 uasset，UAT 不会 stage）
# ---------------------------------------------------------------------------
$looseContent = Join-Path $PkgDir "Content\Realistic"
foreach ($looseName in @("s28_realassets.txt", "s20_samples.txt", "s29_highpoly.txt")) {
    $looseSrc = Join-Path $ProjectRoot ("Content\Realistic\" + $looseName)
    if (Test-Path $looseSrc) {
        New-Item -ItemType Directory -Force -Path $looseContent | Out-Null
        Copy-Item -Force $looseSrc (Join-Path $looseContent $looseName)
        Write-Host ("staged loose content: {0}" -f $looseName)
    } else {
        Write-Host ("warning: missing loose content {0}" -f $looseSrc)
    }
}

# ---------------------------------------------------------------------------
# 5. 启动器 + 包说明（ASCII 内容，避免代码页问题）
# ---------------------------------------------------------------------------
$launchCommon = @(
    '@echo off',
    'setlocal',
    'cd /d "%~dp0"',
    ''
)
$startBat = (@($launchCommon
    'echo world - start screen (random-seed world / load latest save), windowed 1600x900...'
    'start "" "World\Binaries\Win64\World.exe" %WORLD_EXTRA% -windowed -ResX=1600 -ResY=900 -nosplash'
) -join "`r`n")
$startNoMenuBat = (@($launchCommon
    'echo world - direct gameplay (skip start screen; same as -nomenu), windowed 1600x900...'
    'start "" "World\Binaries\Win64\World.exe" %WORLD_EXTRA% -nomenu -windowed -ResX=1600 -ResY=900 -nosplash'
) -join "`r`n")
Set-Content -Path (Join-Path $WinDir "开始游戏.bat") -Value $startBat -Encoding ASCII
Set-Content -Path (Join-Path $WinDir "开始游戏-无菜单.bat") -Value $startNoMenuBat -Encoding ASCII

$readme = @"
world - Development package (S44, 2026-11-22)

Double-click 开始游戏.bat (or World\Binaries\Win64\World.exe) to open the START SCREEN:
  - 开始游戏 : load the latest save if one exists, otherwise generate a new world
               with a random seed (terrain / ore / POI / spawn are all seed-driven,
               and the seed is never shown in the UI)
  - 设置 / 键位帮助 / 退出
  - Esc closes the menu and drops you into the world generated at boot

Command line (same build, no menu):
  World\Binaries\Win64\World.exe -nomenu                 direct gameplay
  World\Binaries\Win64\World.exe -worldseed=12345        pin the boot world seed (reproducible)
  in-game console: world.seed / world.newgame <n> / world.startscreen 1

This package is cooked from the current working tree (S44 start screen + S43
scene purge + S42 seeded world). It is a Development build: the world.* console
commands and debug stats are available.
"@
Write-Utf8Bom (Join-Path $WinDir "README-包说明.txt") $readme

# ---------------------------------------------------------------------------
# 6. 包内自检（turn 42）：必须从「包目录」里跑起来并打印 8/8 才算成功
#    - 参数整串传给 CreateProcess（-ArgumentList 数组会把 -ExecCmds 里的空格拆开，
#      游戏会把 "world.selfcheck" 当 map 名去 Browse，永远等不到结果）
#    - 断言三件事：fixedmap init 行、水体 anchor 行、SELFCHECK PASS
# ---------------------------------------------------------------------------
$PkgExe = Join-Path $PkgDir "Binaries\Win64\World.exe"
if (-not (Test-Path $PkgExe)) { Fail "missing packaged exe: $PkgExe" }
$PkgLog = Join-Path $LogDir "package-selfcheck.log"
if (Test-Path $PkgLog) { Remove-Item -Force $PkgLog }
Write-Host ""
Write-Host "== package selfcheck ==" -ForegroundColor Cyan
$PkgArgs = ('-nomenu -nosplash -windowed -ResX=1280 -ResY=720 -log "-abslog={0}" ' +
            '"-ExecCmds=DisableAllScreenMessages, world.selfcheck 1 120"') -f $PkgLog
$Psi = New-Object System.Diagnostics.ProcessStartInfo
$Psi.FileName = $PkgExe
$Psi.Arguments = $PkgArgs
$Psi.WorkingDirectory = $PkgDir
$Psi.UseShellExecute = $false
$Proc = [System.Diagnostics.Process]::Start($Psi)
$Finished = $Proc.WaitForExit(420000)
if (-not $Finished) {
    # turn 46: 首次 cook 后杀软/索引扫描整包 6.6 GB 会让首启卡 >240 s（19:55 实测 0 进展）。
    # 先杀、等 20 s、重试一次，仍失败才算失败。
    try { $Proc.Kill() } catch { }
    Write-Host "package selfcheck: first attempt timed out, retrying once after 20 s" -ForegroundColor Yellow
    Start-Sleep -Seconds 20
    if (Test-Path $PkgLog) { Remove-Item -Force $PkgLog }
    $Proc = [System.Diagnostics.Process]::Start($Psi)
    $Finished = $Proc.WaitForExit(420000)
    if (-not $Finished) {
        try { $Proc.Kill() } catch { }
        Fail "package selfcheck timed out twice (see $PkgLog)"
    }
}
$ExitCode = $Proc.ExitCode
$PkgText = if (Test-Path $PkgLog) { Get-Content -Raw -Path $PkgLog } else { "" }
$HasInit = $PkgText -match "\[S45\]\[FIXEDMAP\] init: 16x16 blocks x 504 m = 8\.064 km"
$HasWater = $PkgText -match "water anchor=(camera|map-centre) fixedmap=1"
$HasPass = $PkgText -match "SELFCHECK: PASS \(8/8\)"
Write-Host ("package selfcheck: exit={0} init={1} water={2} pass={3}" -f $ExitCode, $HasInit, $HasWater, $HasPass)
if (($ExitCode -ne 0) -or (-not $HasInit) -or (-not $HasWater) -or (-not $HasPass)) {
    Fail "package selfcheck failed (exit=$ExitCode init=$HasInit water=$HasWater pass=$HasPass; log $PkgLog)"
}

Write-Host ""
Write-Host ("PACKAGE OK: {0}" -f $WinDir) -ForegroundColor Green
exit 0
