# world - S5: 生成项目测试地图 Content/Maps/L_Test.umap
#
# 背景：本机没有 git-lfs，而 .gitattributes 把 *.umap 交给 LFS 过滤器，
# 所以地图不直接提交，而是在本机由本脚本从引擎自带模板复制生成（不启动编辑器）。
#
# 用法：
#   pwsh -File Tools/make-test-map.ps1
#   然后把 Config/DefaultEngine.ini 的两处地图改成：
#     GameDefaultMap=/Game/Maps/L_Test
#     EditorStartupMap=/Game/Maps/L_Test
#
# 说明：复制得到的是「引擎模板地图的副本」，工程内可以另存/改；如果不想要副本，
# 也可以直接在 Config/DefaultEngine.ini 里继续用 /Engine/Maps/Templates/Template_Default。

param(
    [string]$EngineRoot = "D:\ue\UE_5.8",
    [string]$Template = "Template_Default",
    [string]$ProjectRoot = (Split-Path -Parent $PSScriptRoot)
)

$ErrorActionPreference = "Stop"

$SourceMap = Join-Path $EngineRoot "Engine\Content\Maps\Templates\$Template.umap"
$ContentMaps = Join-Path $ProjectRoot "Content\Maps"
$TargetMap = Join-Path $ContentMaps "L_Test.umap"

if (-not (Test-Path $SourceMap)) {
    throw "engine template map not found: $SourceMap"
}

if (-not (Test-Path $ContentMaps)) {
    New-Item -ItemType Directory -Path $ContentMaps | Out-Null
}

Copy-Item -Path $SourceMap -Destination $TargetMap -Force

$SrcSize = (Get-Item $SourceMap).Length
$DstSize = (Get-Item $TargetMap).Length
Write-Host "copied $SourceMap ($SrcSize bytes) -> $TargetMap ($DstSize bytes)"
Write-Host "next: set GameDefaultMap=/Game/Maps/L_Test and EditorStartupMap=/Game/Maps/L_Test in Config/DefaultEngine.ini"
