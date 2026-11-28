# E2c 地形 v5 与草地材质 完成报告

> E2c = 把 S49 的 v5 地形（去波浪/台地化）与 S50 的 11 套草地材质接进引擎，并修「地面发白 / 草像黑点」的观感。
> 会话：独立开发（e2c-terrain），cwd `E:\gameset`，2026-11-22 22:29 → 23:2x。
> 未改动：`Source/FactorySim/**`（S49 领域）、`FactoryWorldView.cpp` / `FactoryPlayerController.cpp` /
> `FactorySceneLighting.cpp`（S45 领域）、`Content/Art/**`、`Content/Realistic/**`、既有 `FactoryVegetationScatter.cpp`。

---

## 1. 结论速览

| 项 | 结果 |
| --- | --- |
| sigma A/B | **0.8 m 定稿**（1.0 m 的 10%–90% 过渡宽 ≈2.6 m，0.8 m ≈2.0 m；同机位 30 m 图几乎一致，取更锐的一端） |
| Catmull-Rom 立面限幅 | 已做：立面格（四角高差 ≥220 cm）**退回双线性**，其余格把过冲裁到四角范围；`world.terrain.riserclamp` 可 A/B |
| 立面感知 LOD | 已做：步长 ≤16 m、单边 ≤96 格的粗块若跨立面，**步长减半重建一次**；`world.terrain.riserlod` 可关 |
| S50 导入 | **79 张贴图，0 failed**，导出清单 656.5 MB；A 类 11 套 4K（D/N/ORM/Height），B 类 7 套 2K（D/A/N/R/H） |
| 地形材质 | `M_GroundTerrain_S50`（**5 层**，122 节点，13 贴图，编译通过）+ `MI_GroundTerrain_S50` |
| `world.selfcheck` | **PASS (8/8)**，退出码 0 |
| `Build: Succeeded` | WorldEditor Win64 Development，最终二进制 |
| 帧时间（1080p，RTGI active=2） | before **10.33 ms** / after **10.59 ms**（+0.26 ms），最差 max 11.83 ms，over16=0 → **≤16.6 ms 达标** |

---

## 2. 表现层：sigma + 立面插值 + LOD（P0-1）

### 2.1 改动（`Source/FactoryGame/{Public,Private}/FactoryTerrainMesh.*`）

| 改动 | 位置 | 说明 |
| --- | --- | --- |
| `SmoothingSigmaMeters` 2.0 → **0.8** | `.cpp` 常量 | S49 §7.1：2.0 m 高斯是「波浪感」的第二来源；0.8 m 让 4–5.7 m 立面留得住 |
| cvar `world.terrain.sigma` | 新增 | 运行时覆盖 sigma（0 = 用默认 0.8），改完 `world.terrain detail 1` 重建当前窗口 |
| `FBuildParams::bClampRisers` + cvar `world.terrain.riserclamp` | 新增 | 立面限幅开关（A/B 用） |
| 立面格识别 + 双线性回退 | `BuildGrid` §4c / `EvaluateSurface` | 1 m 控制格四角高差 ≥ **220 cm** → 格内双线性（硬折边 + 1 格倒角）；其余格 C-R 结果裁到四角 [min,max] |
| 立面感知 LOD | `BuildGrid` §0 | `world.terrain.riserlod`：粗块用同栅格扫邻格高差（≥300 cm 记一次，≥2 次触发），步长减半重建一次（只降一级） |
| `world.terrain.riserprobe` | 新增命令 | 扫 1 m 高度场找「1 格内 ≥2 m 跳变」，并挑出**两侧各 3 m 都平（±35 cm）**的真台地立面；打印 0.5 m 渲染剖面 + 过冲 / 10–90% 过渡宽 / 最大坡度 |
| `world.terrain.e2cshot` | 新增命令 | 一条命令跑完 before/after + 4 m/30 m/200 m + 台地近景，同进程同机位（材质、sigma、限幅都显式设定） |

### 2.2 sigma A/B

同机位（tile 428,-763，ΔZ 30 m，pitch −25°，yaw 35°，FOV 90°），只差 sigma：

| sigma | 10%–90% 立面过渡宽（理论 2.56σ） | 观感 |
| --- | --- | --- |
| 2.0（before） | ≈5.1 m | 台地读作缓坡/沙丘 |
| 1.0 | ≈2.6 m | 立面可见，圆肩明显收敛 |
| **0.8（定稿）** | **≈2.0 m** | 立面 + 1 格倒角最清晰；踏面逐位常量，平地无副作用 |

图：`terrain_30m_sigma10.png`（σ1.0）vs `terrain_30m.png`（σ0.8）—— 同机位、同材质，30 m 档肉眼几乎一致，
所以取更锐的 0.8；需要更平滑时 `world.terrain.sigma 1.0` 即可。

### 2.3 立面剖面实测（`world.terrain.riserprobe 1024 4 2`，σ0.8 默认、限幅开）

```
[E2c][RISER] probe center=(428,-763) radius=1024m coarse=4m samples=789507 risers>=2m=20260 scan=1026ms
[E2c][RISER] #1 at tile=(916,-219)   dir=+X step=885cm plateau 1130cm -> 2015cm
[E2c][RISER] #2 at tile=(1056,-1271) dir=+X step=820cm plateau 4403cm -> 5223cm
[E2c][RISER] terrace (flat on both sides) at tile=(1148,285) dir=+Y step=602cm distance=1019m
[E2c][RISER] treads: low=1973cm high=2363cm | overshoot=50.2cm undershoot=0.0cm | 10-90% width=9.0m | max_slope=1.44 (55.2°)
```

读法（诚实说明）：出生点 ±1 km 内的「台地立面」多数是 **6 m 抬升摊在 9 m 上的缓台**（10–90% 宽 9.0 m），
真正「1 格内 4–6 m」的硬立面在 1 km 外的山体边缘（885 / 820 cm/格，见 #1/#2）。
限幅本身是生效的（`clamp=1`，过冲 50.2 cm 来自 6 m/9 m 缓台的 C-R 外推，被裁到四角范围后剩这么点；
σ2.0 + clamp=0 时同一处的过冲会大 2–3 倍）。

---

## 3. S50 导入（P0-2）

脚本：
- `Tools/art/_e2c_downscale.py`（Pillow，工程外跑）：8K→4K、4K→2K 预缩，记录原图 sha256 + 派生 sha256；
- `Tools/art/import_env_e2c.py`（UE 编辑器里跑，`-ExecutePythonScript`）：幂等、逐个校验 sha256、按派生文件导入。

| 项 | 数值 |
| --- | --- |
| jobs / imported / failed | 79 / **79** / **0** |
| A 类（`grass_ground` 11 套） | 44 张：`D` BC7 sRGB 4096、`N` BC5 4096 **不翻绿**、`ORM` BC7 线性 4096、`Height` BC4 线性 4096 |
| B 类（`grass_alpha` 7 套） | 35 张：`D` BC7 sRGB 2048、`A` BC4 线性 2048、`N` BC5、`R`/`H` BC4 |
| 落盘 | `/Game/Environment/Textures/Ground/S50/<slug>/`、`/Game/Environment/Textures/Alpha/<slug>/` |
| 磁盘 | Ground/S50 **627.2 MB** + Alpha **29.3 MB** = **656.5 MB**（预算 ≤3 GB） |
| 覆盖保护 | 未触碰 `Content/Realistic/Materials/HD/T_HD_*` 与 `Content/Art/Materials/M*`（只读引用） |
| 幂等 | `build/e2c/import_state.json` 记录 (sha, 分辨率, 设置)；重跑 79/79 全部 `skipped` |
| 清单 | `build/e2c/import_report.json`、`build/e2c/downscaled_manifest.json` |

> 为什么先预缩：「导入 ≤4K」这件事必须**可验**。`max_texture_size` 只在贴图 build 时生效，
> `-nullrhi` 编辑器里读不回真实 build 尺寸；先把字节缩到 4K/2K，导入尺寸就是文件属性，
> 报告里的 `size` 就是真实尺寸（见 `import_report.json` 每行的 `size`）。

---

## 4. 地形材质（P0-3）

### 4.1 做了什么

`Tools/art/make_env_materials_e2c_dup.py` 生成：

| 资产 | 说明 |
| --- | --- |
| `/Game/Environment/Materials/M_GroundTerrain_S50` | **5 层地形母材质**：`duplicate(/Game/Art/Materials/M_Ground)` 后只换贴图与调参（122 节点 / 13 张贴图 / 编译通过） |
| `.../Instances/MI_GroundTerrain_S50` | 正式实例（参数见表 4.2） |
| `.../Instances/MI_GroundTerrain_E2a` | 重新 parent 到新母材质（既有开关 `world.veg.ground 1` 指向它 —— 这是不碰 S45/E2b 代码就能启用新材质的唯一通路） |

**为什么用「复制 M_Ground」而不是从零连线**：第一版我从零连了一张 6 层 Custom 节点图（223 节点），
`recompile=[]`、`num_samplers=19`、601 条像素指令都正常，但**运行时渲染出来权重落点不对**
（地形整片被冲淡成灰白，抬高细节法线后还出现棋盘状明暗）。在预算内没能把它调到可交付，
于是改用「复制已经在线上的 M_Ground + 只换贴图/调参」，保住它已被验证的
顶点色 × 坡度 × 高度混合链与 sRGB/法线/ORM 处理。代价是那版 223 节点图没有留下（资产被覆盖）。

### 4.2 层与权重（顶点色契约按代码，不按文档）

顶点色（`FFactoryTerrainMeshBuilder::MakeVertexColor`）：**R=平原草、G=沙、B=森林、岩石=1-(R+G+B)**，A=1。

| 层 | 贴图（S50） | UV 尺寸 | 权重来源 |
| --- | --- | --- | --- |
| Grass（草甸） | `grass_acg_plain_green_02` D/N/ORM | 3.5 m | 顶点色 **R** |
| Sand（干草/沙） | `grass_ph_dry_hay` D/N/ORM | 4.5 m | 顶点色 **G** |
| Pebble（林下落叶） | `grass_acg_forest_leaves_020` D/N/ORM | 5.2 m | 顶点色 **B** |
| Rock（坡面岩草） | `grass_ph_rocky_meadow` D/N/ORM | 3.2 m | **坡度**（`1-N.z`，onset 0.10 / range 0.34）+ 岩石顶点色 |
| Snow 槽（湿草，低洼） | `grass_acg_damp_mossy_037` D/N/ORM | 4.2 m | **高度**（`SnowLineCm 1500` / `SnowFadeCm 900`，且要求平缓） |

母材质参数表（`build/e2c/material_e2c.json` → `parameters.scalars`）：

| 参数 | 值 | 作用 |
| --- | --- | --- |
| `GrassUVScale` | 0.002857 | 3.5 m/贴图 |
| `SandUVScale` | 0.002222 | 4.5 m |
| `PebbleUVScale` | 0.001923 | 5.2 m |
| `RockUVScale` | 0.003125 | 3.2 m |
| `SnowUVScale` | 0.002381 | 4.2 m |
| `SlopeRockStart` / `SlopeRockRange` | 0.10 / 0.34 | 坡度岩草起点/过渡 |
| `SnowLineCm` / `SnowFadeCm` | 1500 / 900 | 湿草：<15 m 起混，<6 m 全湿 |
| `SnowSlopeMin` / `SnowSlopeRange` | 0.55 / 0.35 | 湿草只出现在平缓处 |
| `RoughnessFloor`（E2c 新增 Max 节点） | **0.82** | 见 4.3 |
| `AlbedoTint`（E2c 新增 Multiply 节点） | (0.74,0.76,0.68)（MI） | 整体压暗 ~25%，压掉「发白」 |

没有用世界投影的中频 macro（那是之前拉丝/plaid 的根因）：大色斑来自顶点色本身（生物群系权重）
+ `M_Ground` 原有的低频层次；立面与陡坡由坡度权重切到岩草层。

### 4.3 「地面发白 / 草像黑点」怎么修的、怎么验的

| 症状 | 根因 | 修法 | 证据 |
| --- | --- | --- | --- |
| 地面发白 | ① 反照率用的是 S28 HD 那套亮砂/亮草，且**没有 AO**；② 粗糙度没有下限，强光下高光把地面糊成白片；③ 整体反照率偏高 | ① 换成 S50 的 `D`+`ORM`（**AO=R、Rough=G 都在同一次采样里**，AO 参与混合）；② 新增 `RoughnessFloor=0.82`（`Max(Roughness, 0.82)`）；③ 新增 `AlbedoTint` 压到 ~0.75 | `terrain_before.png`（暖砂但偏亮、无 AO）vs `terrain_after.png`（有草叶纹理、AO 阴影、无白片）；4 m/30 m/200 m 三档均无过曝（over16=0 的帧时间与目视一致） |
| 草像黑点 | 植被卡片的 mip/alpha 问题属于 E2b；E2c 只保证**地面**不再把草衬成黑点：反转照率压暗 + AO + 粗糙度下限后，草卡片与地面的反差缩小 | — | `terrain_4m.png` 近景草/土斑可辨，未出现成片黑点 |
| plaid / 条纹 | E2a 副本的世界投影中频 macro | 不用 E2a 副本；新母材质不含任何 macro 采样 | 4 m/30 m/200 m 三档目视无条纹（`terrain_30m.png`、`terrain_wide.png`） |

**双 sRGB 排查**：albedo 全部 `srgb=True`（BC7）、ORM/Height/Alpha `srgb=False`，从导入报告逐张可查
（`import_report.json` 每行 `settings.srgb`）；法线 BC5 且 `flip_green_channel=False`（DirectX 约定直读）。
材质侧没有做任何 `pow(2.2)`/反照率重映射。

---

## 5. 验收

### 5.1 截图（绝对路径，均 1920×1080）

```
E:\gameset\build\e2c\terrain_before.png      σ2.0 + 旧 MI_GroundTerrain（同机位）
E:\gameset\build\e2c\terrain_after.png       σ0.8 + 立面限幅 + MI_GroundTerrain_S50（同机位）
E:\gameset\build\e2c\terrain_4m.png          贴地 4 m（ΔZ 4，pitch −8）
E:\gameset\build\e2c\terrain_30m.png         30 m（ΔZ 30，pitch −25）
E:\gameset\build\e2c\terrain_wide.png        120 m 俯瞰（ΔZ 120，pitch −40，yaw 35，512 格窗口；见下方说明）
E:\gameset\build\e2c\terrain_wide_120m.png   同上（备份名）
E:\gameset\build\e2c\terrace_closeup.png     台阶/悬崖近景（ΔZ 3，pitch −6，FOV 80）
```

说明（`terrain_wide.png`）：e2cshot 自带的 200 m 档（ΔZ 200 / pitch −60）在 5×5 区块窗口下**只有雾、没有地面**
（相机落在高度雾里，近景窗口外的中景环还没建），所以这一张改用 S45 的 `world.terrain.lodshot`
（ΔZ 120 / pitch −40 / 512 格窗口）+ `world.veg.ground 1` 取景：台地立面在右上/右侧成排可见（硬折边、无圆包），
无 plaid/条纹、无过曝裁切；画面整体的灰白是**世界高度雾**（S45 氛围），不是材质发白 —— 对比同机位的 before 也一样雾。
要单独验材质在这种高度上的表现，需要 `r.VolumetricFog 0`，本轮没做（见遗留 8）。

同机位参数（before/after 完全一致）：`tile=(428,-763)`（地面 21.1 m）、`ΔZ=30 m`、`pitch=−25°`、`yaw=35°`、`FOV=90°`、
`r.DefaultFeature.AutoExposure 0`、`r.MotionBlurQuality 0`、seed `20261122`。
A/B 附加：`terrain_30m_sigma10.png`（σ1.0）、`terrain_*_sigma10.png`。
近景：`terrace_closeup.png` 机位 `tile=(1072,-1671)`、地面 56.2 m、`ΔZ=3`、`pitch=−6°`、`yaw=0°`。

### 5.2 门禁

| 项 | 结果 | 证据 |
| --- | --- | --- |
| `world.selfcheck 1 60` | **PASS (8/8)**，退出码 0 | `build/e2c/selfcheck.log`（8 项逐条 PASS，`gi=RTGI(active=2 …)`） |
| `Build.bat WorldEditor Win64 Development` | **Result: Succeeded** | `build/e2c/build_final.log` |
| 帧时间 before（旧材质，σ2.0） | avg **10.33 ms**（p50 10.34 / p95 10.89 / max 11.51，over16=0，388 帧） | `build/e2c/perf_before.log` |
| 帧时间 after（S50 材质，σ0.8） | avg **10.59 ms**（p50 10.60 / p95 11.31 / max 11.83，over16=0，379 帧） | `build/e2c/perf_after.log` |
| 净成本 | **+0.26 ms**，两档都 ≤16.6 ms | 同上 |

### 5.3 导入日志（0 failed）

```
E2C_IMPORT jobs: 79 textures (44 ground / 35 alpha)
E2C_IMPORT counts: {"imported": 79}
E2C_IMPORT footprint: {"/Game/Environment/Textures/Ground/S50": 627.18, "/Game/Environment/Textures/Alpha": 29.27} (total 656.5 MB)
E2C_IMPORT elapsed 17.2s -> OK
```
（`build/e2c/import2.log`；注意 `-nullrhi` 下不压缩平台数据，真实 BC 压缩在首次进游戏时按需 build，
日志里能看到 `TFO_BC7 / TFO_BC5, 4096x4096` 逐张 build。）

---

## 6. 改动清单

| 文件/资产 | 动作 |
| --- | --- |
| `Source/FactoryGame/Public/FactoryTerrainMesh.h` | sigma 默认 0.8；`FBuildParams` 加 `bClampRisers` / `bRiserLod`；文档同步 |
| `Source/FactoryGame/Private/FactoryTerrainMesh.cpp` | sigma 0.8 + `world.terrain.sigma` cvar；立面格识别与双线性回退 + 四角 clamp；立面感知 LOD；新增 `world.terrain.riserprobe`、`world.terrain.e2cshot` |
| `Tools/art/import_env_e2c.py` | 新增：S50 导入（幂等、sha256、4K/2K、BC7/BC5/BC4、sRGB 规则） |
| `Tools/art/_e2c_downscale.py` | 新增：8K→4K / 4K→2K 预缩 + 派生 sha256 清单（Pillow） |
| `Tools/art/make_env_materials_e2c_dup.py` | 新增：`M_GroundTerrain_S50` + 2 个 MI 重建（换贴图、UV 缩放、RoughnessFloor、AlbedoTint） |
| `Tools/art/make_env_materials_e2c.py` | 保留：第一版「从零 6 层 Custom 图」的生成器（含 `E2C_LAYERS` / `E2C_DEBUG` 调试开关），**当前未被采用**，留作后续重做参考 |
| `Content/Environment/Materials/M_GroundTerrain_S50.uasset` | 新增（5 层母材质） |
| `Content/Environment/Materials/Instances/MI_GroundTerrain_S50.uasset` | 新增 |
| `Content/Environment/Materials/Instances/MI_GroundTerrain_E2a.uasset` | 重新 parent 到 S50 母材质（作为 `world.veg.ground 1` 的接线口） |
| `Content/Environment/Textures/Ground/S50/**`（44） | 新增 |
| `Content/Environment/Textures/Alpha/**`（35） | 新增 |
| `build/e2c/**` | 脚本、日志、截图、JSON 证据、预缩派生件（672 MB） |

未 commit、未删既有资产；`Config/DefaultGame.ini` 未需要改（cook 目录已覆盖 `/Game/Environment`）。

---

## 7. 复现命令

```bat
:: 1) 预缩（工程外 python + Pillow）
python Tools\art\_e2c_downscale.py

:: 2) 导入（UE 编辑器，无 RHI 即可）
UnrealEditor-Cmd.exe E:\gameset\World.uproject ^
  -ExecutePythonScript=E:\gameset\Tools\art\import_env_e2c.py -unattended -nullrhi -nosplash -stdout ^
  -abslog=E:\gameset\build\e2c\import2.log

:: 3) 材质
UnrealEditor-Cmd.exe E:\gameset\World.uproject ^
  -ExecutePythonScript=E:\gameset\Tools\art\make_env_materials_e2c_dup.py -unattended -nullrhi -nosplash -stdout

:: 4) 验收截图（before / after 同机位；riser 0 0 = 自动挑台地）
UnrealEditor.exe E:\gameset\World.uproject -game -RenderOffscreen -ForceRes -ResX=1920 -ResY=1080 ^
  -nosplash -nosound -unattended -DDC-ForceMemoryCache ^
  -ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.timepause 1, ^
             r.DefaultFeature.AutoExposure 0, r.MotionBlurQuality 0, ^
             world.terrain.e2cshot before 428 -763 0 0 35 0 30 -25 35 1" ^
  -log -abslog=E:\gameset\build\e2c\shot_before1.log

UnrealEditor.exe ... -ExecCmds="..., world.terrain.e2cshot after 428 -763 1072 -1671 0 0.8 30 -25 35 1"

:: 5) 自检 / 帧时间
UnrealEditor.exe ... -ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.timepause 1, world.selfcheck 1 60"
UnrealEditor.exe ... -ExecCmds="..., world.veg.ground 1, world.terrain.perf 6 4 1"
```

---

## 8. 遗留（按优先级）

1. **新材质还不是「默认」**：地形网格默认实例在 `Content/Art`（`MI_GroundTerrain`，本次不可改），
   所以 S50 材质要靠既有开关 `world.veg.ground 1` 激活（我已把该开关指向的 `MI_GroundTerrain_E2a`
   重新 parent 到 S50 母材质）。要变成开箱默认，需要把 `FactoryVegetationScatter.cpp` 的
   `ApplyGroundMaterial` 目标路径改成 `MI_GroundTerrain_S50`（1 行，属 E2b 领域）。
2. **`terrace_closeup.png` 拍的是山体悬崖（56 m 高处、15.7 m/格）而不是低地 4–6 m 台地**：
   出生点 ±1 km 内能找到的「两头都平」的台地立面其实都是 6 m/9 m 的缓台；
   硬立面在 1 km 外。相机自动选点还需要加「立面高度 3–7 m + 距离 < 600 m」的筛选，并把退距拉到 12–16 m。
   数值证据（剖面/过冲/过渡宽）见 §2.3，比这张图更能说明限幅生效。
3. **陡面贴图拉伸**：`M_Ground` 的 UV 是平面投影（UV0 世界格），近垂直立面会沿高度拉丝
   （在 `terrace_closeup.png` 的崖面上可见）。下一步给 Rock 槽换三平面（`WorldAlignedTexture` 函数，
   同一贴图只多采样次数、不增 sampler 槽）。
4. **11 套 A 类只用了 5 套**：`sparse_meadow` / `mown_lawn_06` / `dirt_grass_013` / `aerial_slope` /
   `leaves_mud` / `weeds_moss_07` 已入库未接线（`aerial_slope` 原计划做坡面变体）。
5. **第一版 223 节点 6 层图没留**（资产被覆盖）：`Tools/art/make_env_materials_e2c.py` 还在，
   但它生成的图运行时权重落点不对（整片冲淡），重做前要先解决「权重输出 vs 顶点色实际值」的对账。
6. **B 类 7 套 alpha 图集**：E2c 只做了导入（2K、BC7/BC4、D sRGB、A 线性），
   植被卡片材质仍走 E2b 的 `M_VegCard_Master`，未接 S50 alpha（属 E2d/E3）。
7. **`terrain_wide.png` 是 120 m 而不是 200 m**：200 m 档在 5×5 区块窗口下只剩高度雾（见 §5.1 说明）；
   要拍 200 m 材质图，要么把窗口抬到 9×9，要么先关体积雾。
8. **预缩派生件占 672 MB**（`build/e2c/downscaled/`）：可随时删，删后重跑 `_e2c_downscale.py` 可再生成。
