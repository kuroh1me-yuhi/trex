#Requires -Version 5.1
<#
.SYNOPSIS
    world 开发环境自检：git / CMake / Ninja / g++ / Python（S0–S4），
    UE 5.8.4 / Visual Studio 2022 / git-lfs（S5 起）。
.DESCRIPTION
    打印每项工具的版本与安装指引。
    - 默认：S0–S4 必需项（git/cmake/ninja/g++/python）缺失时退出码 1；引擎项只警告。
    - -Strict：UE / VS / git-lfs 缺失也返回退出码 1。装完引擎后用它做验收。
.EXAMPLE
    pwsh -NoProfile -File Tools/env-check.ps1
.EXAMPLE
    pwsh -NoProfile -File Tools/env-check.ps1 -Strict
#>
[CmdletBinding()]
param(
    [switch]$Strict
)

$ErrorActionPreference = 'Continue'

$script:Rows = New-Object System.Collections.Generic.List[object]
$script:CoreMissing = New-Object System.Collections.Generic.List[string]
$script:EngineMissing = New-Object System.Collections.Generic.List[string]

function Add-Row {
    param(
        [string]$Name,
        [string]$Status,
        [string]$Detail,
        [string]$Hint = '',
        [string]$Group = 'core'
    )

    $script:Rows.Add([pscustomobject]@{
        Name   = $Name
        Status = $Status
        Detail = $Detail
        Hint   = $Hint
        Group  = $Group
    })

    if ($Status -eq 'MISS') {
        if ($Group -eq 'core') { $script:CoreMissing.Add($Name) }
        elseif ($Group -eq 'engine') { $script:EngineMissing.Add($Name) }
    }
}

function Get-FirstLine {
    param([string]$Text)

    if ([string]::IsNullOrWhiteSpace($Text)) { return '' }
    $lines = @($Text -split "`r?`n" | Where-Object { $_.Trim() -ne '' })
    if ($lines.Count -eq 0) { return '' }
    return $lines[0].Trim()
}

function Invoke-Probe {
    param([string]$FilePath, [string[]]$Arguments)

    try {
        $output = & $FilePath @Arguments 2>&1
        if ($LASTEXITCODE -ne 0) { return $null }
        return ($output | Out-String)
    }
    catch {
        return $null
    }
}

function Test-Executable {
    param([string]$Name)
    return [bool](Get-Command $Name -ErrorAction SilentlyContinue)
}

function Find-UnrealEngine {
    $candidates = New-Object System.Collections.Generic.List[string]

    if ($env:UE_ROOT) { $candidates.Add($env:UE_ROOT) }

    $registryRoot = 'HKLM:\SOFTWARE\EpicGames\Unreal Engine'
    if (Test-Path $registryRoot) {
        foreach ($key in Get-ChildItem $registryRoot -ErrorAction SilentlyContinue) {
            $location = (Get-ItemProperty -Path $key.PSPath -ErrorAction SilentlyContinue).InstallLocation
            if ($location) { $candidates.Add($location) }
        }
    }

    $bases = @(
        (Join-Path $env:ProgramFiles 'Epic Games'),
        'C:\Epic Games',
        'D:\Epic Games',
        'E:\Epic Games',
        'F:\Epic Games',
        'F:\UE',
        'D:\UE'
    )

    foreach ($base in $bases) {
        if ($base -and (Test-Path $base)) {
            foreach ($dir in Get-ChildItem $base -Directory -ErrorAction SilentlyContinue) {
                if ($dir.Name -like 'UE_5.*') { $candidates.Add($dir.FullName) }
            }
        }
    }

    $seen = @{}
    foreach ($candidate in $candidates) {
        if (-not $candidate) { continue }
        $normalized = $candidate.TrimEnd('\')
        if ($seen.ContainsKey($normalized)) { continue }
        $seen[$normalized] = $true

        $editor = Join-Path $normalized 'Engine\Binaries\Win64\UnrealEditor.exe'
        if (Test-Path $editor) {
            return [pscustomobject]@{
                Path    = $normalized
                Version = (Split-Path $normalized -Leaf)
            }
        }
    }

    return $null
}

function Find-VisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { return $null }

    $pathArgs = @(
        '-latest', '-products', '*',
        '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
        '-property', 'installationPath'
    )
    $installPath = & $vswhere @pathArgs 2>$null
    if (-not $installPath) { return $null }

    $versionArgs = @(
        '-latest', '-products', '*',
        '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
        '-property', 'installationVersion'
    )
    $installVersion = & $vswhere @versionArgs 2>$null

    return [pscustomobject]@{
        Path    = (@($installPath)[0]).Trim()
        Version = (@($installVersion)[0]).Trim()
    }
}

Write-Host '=========================================='
Write-Host ' world 环境自检'
Write-Host (" {0}  PowerShell {1}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $PSVersionTable.PSVersion)
Write-Host '=========================================='

# ---- S0-S4: engine-independent toolchain ----

if (Test-Executable 'git') {
    $version = Get-FirstLine (Invoke-Probe 'git' @('--version'))
    Add-Row 'git' 'OK' $version
}
else {
    Add-Row 'git' 'MISS' '未找到 git' 'winget install --id Git.Git -e   或   https://git-scm.com/download/win'
}

if (Test-Executable 'cmake') {
    $version = Get-FirstLine (Invoke-Probe 'cmake' @('--version'))
    Add-Row 'cmake' 'OK' $version
}
else {
    Add-Row 'cmake' 'MISS' '未找到 cmake' 'winget install --id Kitware.CMake -e   或   https://cmake.org/download/'
}

if (Test-Executable 'ninja') {
    $version = Get-FirstLine (Invoke-Probe 'ninja' @('--version'))
    Add-Row 'ninja' 'OK' $version
}
else {
    Add-Row 'ninja' 'MISS' '未找到 ninja' 'winget install --id Ninja-build.Ninja -e   或   https://github.com/ninja-build/ninja/releases'
}

if (Test-Executable 'g++') {
    $version = Get-FirstLine (Invoke-Probe 'g++' @('--version'))
    Add-Row 'g++' 'OK' $version '安装 MinGW-w64（MSYS2 或 winlibs），把 bin 目录加进 PATH'
}
else {
    Add-Row 'g++' 'MISS' '未找到 g++' '安装 MinGW-w64：https://www.msys2.org/ 或 https://winlibs.com/ ，把 bin 加进 PATH'
}

$pythonPath = $null
$pythonNote = ''
if (Test-Executable 'python') {
    $pythonPath = (Get-Command python).Source
}
if (-not $pythonPath) {
    $runtimePython = Join-Path $HOME '.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'
    if (Test-Path $runtimePython) {
        $pythonPath = $runtimePython
        $pythonNote = '（DSH 内置）'
    }
}

if ($pythonPath) {
    $version = Get-FirstLine (Invoke-Probe $pythonPath @('--version'))
    Add-Row 'python' 'OK' ("{0}{1}  {2}" -f $version, $pythonNote, $pythonPath)
}
else {
    Add-Row 'python' 'MISS' '未找到 python' 'winget install --id Python.Python.3.12 -e   或   https://www.python.org/downloads/'
}

# ---- S5+: engine toolchain ----

$engine = Find-UnrealEngine
if ($engine) {
    Add-Row 'UE' 'OK' ("{0}  {1}" -f $engine.Version, $engine.Path) '按 game/11 第 1 节锁定 5.8.4；不要用 5.9 Preview' 'engine'
}
else {
    Add-Row 'UE 5.8.4' 'MISS' '未找到 UnrealEditor.exe' 'Epic Games Launcher -> 库 -> 添加 5.8.4；步骤见 game/环境安装清单.md' 'engine'
}

$visualStudio = Find-VisualStudio
if ($visualStudio) {
    Add-Row 'Visual Studio 2022' 'OK' ("{0}  {1}" -f $visualStudio.Version, $visualStudio.Path) '' 'engine'
}
else {
    Add-Row 'Visual Studio 2022' 'MISS' '未找到带 C++ 工具链的 VS' '安装 VS 2022 Community + “使用 C++ 的游戏开发”工作负载；见 game/环境安装清单.md' 'engine'
}

$gitLfsVersion = $null
if (Test-Executable 'git') {
    $gitLfsVersion = Get-FirstLine (Invoke-Probe 'git' @('lfs', 'version'))
}
if ($gitLfsVersion) {
    Add-Row 'git-lfs' 'OK' $gitLfsVersion '装完后执行一次 git lfs install' 'engine'
}
else {
    Add-Row 'git-lfs' 'MISS' '未找到 git-lfs' 'winget install --id GitHub.GitLFS -e  然后执行 git lfs install' 'engine'
}

# ---- disk space (the repo root drive) ----

$repoRoot = Split-Path $PSScriptRoot -Parent
$driveName = $null
try { $driveName = (Get-Item $repoRoot).PSDrive.Name } catch { }
if ($driveName) {
    $drive = Get-PSDrive -Name $driveName -ErrorAction SilentlyContinue
    if ($drive -and $null -ne $drive.Free) {
        $freeGb = [math]::Round($drive.Free / 1GB, 1)
        $flag = if ($freeGb -lt 120) { 'WARN' } else { 'OK' }
        Add-Row '磁盘' $flag ("{0}: 剩余 {1} GB" -f $driveName, $freeGb) 'UE 5.8.4 + VS 2022 + 中间文件建议预留 200 GB' 'info'
    }
}

if (Test-Executable 'dotnet') {
    $version = Get-FirstLine (Invoke-Probe 'dotnet' @('--version'))
    if ($version) {
        Add-Row '.NET SDK' 'OK' $version '' 'info'
    }
    else {
        Add-Row '.NET SDK' 'WARN' 'dotnet 宿主存在，但没有安装 SDK' '需要写 C# 工具时再装：winget install --id Microsoft.DotNet.SDK.8 -e' 'info'
    }
}

# ---- report ----

Write-Host ''
foreach ($row in $script:Rows) {
    $marker = switch ($row.Status) {
        'OK' { '[ OK ]' }
        'MISS' { '[MISS]' }
        'WARN' { '[WARN]' }
        default { '[INFO]' }
    }
    Write-Host ("{0} {1,-20} {2}" -f $marker, $row.Name, $row.Detail)
    if ($row.Status -ne 'OK' -and $row.Hint) {
        Write-Host ("       -> {0}" -f $row.Hint)
    }
}

Write-Host ''
if ($script:CoreMissing.Count -eq 0) {
    Write-Host '[ OK ] S0-S4 工具链齐全（git / CMake / Ninja / g++ / Python）'
}
else {
    Write-Host ('[MISS] S0-S4 工具链缺少：{0}' -f ($script:CoreMissing -join ', '))
}

if ($script:EngineMissing.Count -eq 0) {
    Write-Host '[ OK ] S5 引擎工具链齐全（UE / VS / git-lfs）'
}
else {
    Write-Host ('[WARN] S5 引擎工具链缺少：{0}' -f ($script:EngineMissing -join ', '))
    Write-Host '       安装步骤：game/环境安装清单.md'
}

Write-Host ''
Write-Host '下一步：'
Write-Host '  - S0-S4：只需要上面 S0-S4 工具链，直接跑 cmake / ctest（见 README.md）。'
Write-Host '  - S5 起：装完 UE 5.8.4 + VS 2022 + git-lfs 后执行 git lfs install，再用 -Strict 复检。'

if ($script:CoreMissing.Count -gt 0) { exit 1 }
if ($Strict -and $script:EngineMissing.Count -gt 0) { exit 1 }
exit 0
