# E2d 植被着色与调色 完成报告

> 会话：独立开发（e2d-foliage），cwd `E:\gameset`。2026-11-23 00:07 开工，00:24 被叫停（甲方让出构建通道），
> 08:06 解禁后补完验收（10 m 对图 / 亮度差量化 / 帧时间 / 黄金时段第二版 / moonlit 证据）。
> 未改动：`Source/FactorySim/**`、`FactoryTerrainMesh.*`、`FactoryWorldView.*`、
> `FactoryPlayerController.cpp`、`Content/Art/**`、`Content/Realistic/**`（只读引用）。
> 未 commit、未删资产。

---

## 1. 结论速览

| 项 | 结果 | 状态 |
| --- | --- | --- |
| **P0-1 卡片光照** | `M_VegCard_Master` → **TwoSidedFoliage + SubsurfaceColor + 法线向世界 up 弯**；草地 2 m 图黑点消失：卡片遮罩内近黑像素 **16.0 % → 1.7 %**，卡片亮度中位 **0.153 → 0.258**；草地 ROI 近黑 **6.3 % → 0.1 %** | ✅ |
| **卡片 / 相邻地面亮度差** | 2 m **+2.1 %**（中位 −5.3 %）、10 m **+15.6 %**（中位 −1.1 %）、30 m **−12.7 %**（中位 −21.9 %），全部在 **±30 %** 内 | ✅ |
| 逐实例色调 | `PerInstanceCustomData`×2；实测 `cards=76537 brightness min=0.880 mean=1.000 max=1.120` | ✅ |
| **P0-2 时间调色** | 黄金天空 **色相 33°（20–35 ✓）/ 饱和 0.53（≤0.55 ✓）**；正午地面中位 **0.42（0.35–0.5 ✓）**；黄昏地面 **0.42 → 0.25（≤0.30 ✓）** | ✅ |
| **moonlit 阈值** | −25° → **−30°**；19.6 h（elev **−25.2°**）日志 **`slot=moonlit`**，旧阈值下这一档是 starry；19.9 h（−29.6°）仍在 moonlit | ✅ |
| **帧时间（1080p RTGI）** | 帧 p50 **12.01 ms** / p95 **12.93 ms** / max 42.20 / over16 4·329；**GPU Frame Time 10.57 ms ≤ 16.6 ms** | ✅ |
| `world.selfcheck` | **PASS (8/8)**（`build/e2d/selfcheck2.log`） | ✅ |
| `Build` | **Succeeded**（`-FromMsBuild -NoUBA`，`build/e2d/build_final2.log`） | ✅ |
| P1（石柱亮度 / impostor 色相） | 未做（石柱在 `FactorySceneContentView.cpp`，不在本阶段写权限内；见 §8） | — |

---

## 2. P0-1 卡片光照修复

### 2.1 根因（素材 texel 级证据）

1. 源素材 `ArtStaging/S47_Vegetation/baked_cards/*/normal.png` 的法线均值（切线空间，按 alpha 遮罩统计）：
   `(Nx, Ny, Nz) = (0.00, **+0.42**, +0.54)`（`baked_grass_gm01_tall`）。
2. 卡片是**竖直** quad，`CardQuat()` 给出的切线基是 `(右, **下**, 卡片法线)` —— 贴图里的 `+Y`
   （图里朝上）落到世界里是**朝下**。法线整体朝下倾 0.42，太阳 62° 时 `N·L ≈ 0`：
   一半卡片完全拿不到直射光，只剩余天空环境光。
3. 颜色对得上：修复前卡片像素亮度 **p05 = 0.003（线性）**，旁边草地 **0.15**。
4. 母材质原状（`build/e2d/probe_before.json`）：`MSM_DEFAULT_LIT` / `BLEND_MASKED` / `two_sided=True` /
   76 节点，`MP_NORMAL` 直接吃 `NormalTex`。

### 2.2 改法（全部在母材质，7 个 `MI_baked_*` 自动继承）

`Tools/art/make_vegcard_master_e2d.py` 确定性重建（atlas UV / 风 WPO / 遮罩 / DebugOpaque / AlphaScale
与 E2b 版逐节点一致，17.16 % 风证据仍成立）：

| 项 | 值 |
| --- | --- |
| ShadingModel | `MSM_TWO_SIDED_FOLIAGE`（不可用时依次回退 `MSM_SUBSURFACE` / `MSM_SUBSURFACE_PROFILE`） |
| SubsurfaceColor | `(0.10, 0.22, 0.05)` |
| Two-Sided | `true` |
| 法线策略 | 竖直卡片只绕 Z 旋转 ⇒ 世界 up **恒等于切线 −Y**，于是「lerp(卡片法线, up, k)」可写成常量切线向量：<br>`N_ts = normalize((Nmap.x·NormalDetail, Nmap.y·NormalDetail − NormalUpBlend, 1 − NormalUpBlend))`<br>`NormalUpBlend = 0.65`、`NormalDetail = 0.35`（法线贴图只留平面内细节） |
| 逐实例变化 | `CD0` 亮度（默认 1.0，C++ 写 0.88–1.12）、`CD1` 冷暖（默认 0.5）<br>`BaseColor = albedo · Tint · lerp(TintCool(0.88,1.00,0.92), TintWarm(1.06,1.00,0.82), CD1) · CD0` |
| 其它 | `Roughness 0.85`、`Specular 0`、`OpacityMask = saturate(D.a·AlphaScale)`、`DebugOpaque`、阴影仍关（E3 结论） |

C++（`FactoryVegetationScatter.cpp`）：卡片桶 `NumCustomDataFloats = 2`（首个 `AddInstance` 前），
逐实例用**位置哈希** `GetTypeHash(FIntPoint(cm))` → `SetCustomDataValue(i,0,0.88–1.12)`、
`SetCustomDataValue(i,1,0–1)`，重建时打一行 `[E2dVEG] per-instance tint: …`。
哈希而非顺序随机，保证同存档/同重建**颜色可复现**。

### 2.3 修复效果（同机位 A/B）

`build/e2d/grass_2m_before.png` → `build/e2d/grass_2m_fixed.png`，ROI `x300–1700 / y620–1000`：

| 指标 | 修复前 | 修复后 |
| --- | --- | --- |
| 近黑像素（线性亮度 < 0.02） | **6.3 %**（全帧 ROI）/ 16.0 %（卡片遮罩内） | **0.1 %** / **1.7 %** |
| 卡片遮罩内亮度中位 | 0.153 | **0.258** |
| 草地 ROI 亮度中位 | 0.192 | 0.285 |
| 平均 sRGB RGB | 109 / 122 / 53 | 132 / 153 / 69 |
| 绿通道超出红通道 | +0.049 | +0.083 |

---

## 3. 卡片 / 相邻地面亮度差（量具：`Tools/art/_e2d_card_stats.py`）

方法：同机位拍「植被开 / 植被关」两张，`mask = |linear(on) − linear(off)| > 0.01`（覆盖卡片 +
0–20 m 真草几何）；`cards` = mask 内亮度，`ground` = mask 外扩 19 px 环带亮度。

| 机位 | 卡片 L50 | 相邻地面 L50 | 比值（均值） | 比值（中位） | 卡片内近黑 |
| --- | --- | --- | --- | --- | --- |
| **2 m fixed** | 0.258 | 0.272 | **+2.1 %** | −5.3 % | 1.7 % |
| **10 m fixed** | 0.237 | 0.240 | **+15.6 %** | −1.1 % | 1.8 % |
| 30 m fixed | 0.249 | 0.319 | −12.7 % | −21.9 % | 0.6 % |
| 2 m **before**（同一遮罩/机位） | 0.153 | 0.186 | −12.1 % | −17.7 % | **16.0 %** |

结论：三个机位全部落在 **±30 %** 内（最差中位 −21.9 % @30 m）。
「before 的均值比也只有 −12 %」是因为旧卡片是**双峰分布**——朝光的一半亮、背光的一半纯黑，
均值把两半平均掉了；真正的差别在分布：卡片亮度中位 0.153 → 0.258、遮罩内近黑占比 16.0 % → 1.7 %。

---

## 4. 帧时间（1080p / RTGI / 无 FX）

`world.e2d.run tod 88 -659 35` 的 tod 组末尾：12.4 h、35 m / pitch −12、`world.veg.rebuild` 后
**warmup 6 s + 采样 4 s**，随后 `ProfileGPU` 抓一帧 GPU 分解。

| 指标 | 值 |
| --- | --- |
| 帧数 | 329 |
| 帧时间 avg | 12.24 ms |
| **p50 / p95** | **12.01 / 12.93 ms** |
| max | 42.20 ms（一次 hitch） |
| over16.6 | 4 帧（1.2 %） |
| **GPU Frame Time（ProfileGPU，frame 5103）** | **10.57 ms ≤ 16.6 ms** ✅ |

证据：`build/e2d/tod3.log` 的 `[E2d] perf tod_noon_1080p_rtgi: frames=329 …` 与
`LogRHI: GPU Profile for Frame 5103 … - Frame Time : 10.57ms`。

---

## 5. P0-2 时间调色

### 5.1 旋钮（`FactorySceneLighting.cpp/.h`）

| 旋钮 | E3 | E2d 最终 | 为什么 |
| --- | --- | --- | --- |
| 太阳色温 | 3200→6200 K（`SetUseTemperature`） | **保留曲线**，经 `MakeFromColorTemperature` 后按 `SunTempSaturation 0.85` 往亮度去饱和 | 纯 3200 K 的橙 + 暖雾 + 暖天空 = 整片红棕 |
| Twilight 雾色权重 | `Twilight·0.85` | `Twilight·**0.35**` | 黄金时段 62 % 雾色是红棕 |
| 方向性雾散射 | `Twilight`，(1,0.46,0.20) | `Twilight·**0.5**`，(1,0.58,0.34) | 同上 |
| 雾密度 twilight 加厚 | `1+0.3·T` | `1+**0.1**·T` | 曝光一抬雾就发白 |
| 黄金时段曝光 | 无 | `1.6·Twilight·GoldenWeight`，`GoldenWeight=clamp(elev/3+0.5,0,1)` | 手动曝光不跟随；只补「太阳在地平线上」那段 |
| 黄昏曝光 | 无 | **`−0.6·Twilight·(1−GoldenWeight)`** | 夜间补偿已在抬曝光，黄昏实测 0.42 → 0.25 |
| 黄金饱和度 | 1.12 固定 | `ColorSaturation·lerp(1, **0.70**, Twilight·GoldenWeight)`，对比度 `lerp(1,0.94,…)` | 0.55 时整片发灰橄榄 |
| 黄金色相修正 | —— | **`TwilightColorGain (1.02, 0.93, 0.99)`** 按 twilight 权重乘进 `ColorGain` | 39° 偏黄 → 33° |
| 正午曝光 | `−0.5 EV·DayScale` | `−0.1 EV·DayScale` | 正午地面中位 0.29 → 0.42 |
| moonlit 阈值 | `elev ≥ −25°` | `elev ≥ **−30°**` | −25.2 那档原本直接掉进 starry |
| 新增命令 | — | `world.e2d.run <grass\|tod\|perf>`；`world.look twilight_ev/twilight_sat/twilight_contrast/twilight_fog/twilight_dir/sun_temp_sat` | 一次进程拍完同机位/开对照，落 `build/e2d/` |

`DescribeTimeOfDay()` 追加 `twilight=… tw_ev=…`，日志可核对每帧权重与额外曝光。

### 5.2 前后统计（`Tools/art/_e3_color_stats.py`：天空=上 1/3，地面=下 2/3，线性 Rec.709）

**改造前**（`build/e2d/before/*.png`，E3 产物）：

| 图 | 天空 RGB | 天空色相 | 天空饱和 | 天空 L50 | 地面 RGB | 地面色相 | 地面饱和 | 地面 L50 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| timeofday_noon | 157/165/190 | 225° | 0.17 | 0.37 | 144/140/90 | 58° | 0.41 | 0.29 |
| timeofday_golden | 68/34/10 | **25°** | **0.85** | **0.02** | 62/50/37 | 36° | 0.40 | **0.04** |
| timeofday_dusk | 26/42/72 | 219° | 0.66 | 0.02 | 96/112/107 | 158° | 0.25 | 0.16 |
| timeofday_night | 20/38/66 | 217° | 0.70 | 0.02 | 49/61/58 | 159° | 0.32 | 0.04 |

**改造后**（`build/e2d/timeofday_*_fixed.png`）：

| 图 | 天空 RGB | 天空色相 | 天空饱和 | 天空 L50 | 地面 RGB | 地面色相 | 地面饱和 | 地面 L50 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| timeofday_noon_fixed | 189/195/207 | 219° | 0.09 | 0.54 | 175/176/116 | 61° | 0.36 | **0.42** ✅ |
| timeofday_golden_fixed | 106/80/49 | **33°** ✅ | **0.53** ✅ | 0.08 | 112/103/89 | 39° | 0.23 | 0.14 |
| timeofday_dusk_fixed | 26/44/75 | 218° | 0.68 | 0.02 | 119/138/138 | 178° | 0.23 | **0.25** ✅ |
| timeofday_night_fixed | 26/49/86 | 217° | 0.71 | 0.03 | 55/98/125 | 200° | 0.57 | 0.10 |
| timeofday_night199_fixed（19.9 h） | 21/38/66 | 217° | 0.69 | 0.02 | 22/38/44 | 190° | 0.54 | 0.02 |

**门禁对照**

| 门禁 | 目标 | 实测 | 判定 |
| --- | --- | --- | --- |
| 黄金天空色相 | 20–35° | **33°**（0.85→0.53 饱和） | ✅ |
| 黄金天空饱和 | ≤ 0.55 | **0.53** | ✅ |
| 正午地面中位亮度 | 0.35–0.5 | **0.42** | ✅ |
| 黄昏地面中位亮度 | ≤ 0.30 | **0.42 → 0.25** | ✅ |
| 夜间 | 有月光档 | 19.6 h −25.2° = moonlit；19.9 h −29.6° = moonlit | ✅ |

---

## 6. moonlit 证据（阈值 −25° → −30°）

- `build/e2d/tod3.log`：
  `[E3][SKY] slot=moonlit elev=-25.2deg hour=19.60 …` —— 旧阈值（`elev >= -25`）下这一档是 **starry**，
  现在落在 moonlit（`PickSkySlug` 的判据改成 `>= -30`）。
- 19.9 h（`time set: time=19.90h … elev=-29.6deg`）仍在 moonlit 一侧（无切换日志 = 未换图）。
- 说明：**20.8 h 的太阳高度是 −41.7°**（`62·sin((h−6)/12·π)`），按设计就该是 starry；
  阈值 −30° 对应的时刻是 19.9 h，所以证据图取在 19.9 h。

---

## 7. 截图与证据文件（绝对路径）

```
E:\gameset\build\e2d\grass_2m_before.png            修复前（同机位）
E:\gameset\build\e2d\grass_2m_fixed.png             修复后 2 m
E:\gameset\build\e2d\grass_2m_noveg.png             修复后 2 m（关植被，用于遮罩）
E:\gameset\build\e2d\grass_10m_fixed.png            修复后 10 m
E:\gameset\build\e2d\grass_10m_noveg.png            修复后 10 m（关植被）
E:\gameset\build\e2d\e2d_grass_30m.png / _noveg     30 m 对图
E:\gameset\build\e2d\timeofday_noon_fixed.png
E:\gameset\build\e2d\timeofday_golden_fixed.png
E:\gameset\build\e2d\timeofday_dusk_fixed.png
E:\gameset\build\e2d\timeofday_night_fixed.png      19.6 h（moonlit）
E:\gameset\build\e2d\timeofday_night199_fixed.png   19.9 h（−29.6°，阈值边界）
E:\gameset\build\e2d\before\                       改造前 6 张（E3 原图备份）
```

统计/日志：`build/e2d/{before,tod3}_stats.json|md`、`build/e2d/card_stats.json`、
`build/e2d/material_e2d.json`、`build/e2d/probe_before.json`、
`build/e2d/{tod3,grass2,selfcheck2,build_final2}.log`。

---

## 8. 改动文件

| 文件 | 改动 |
| --- | --- |
| `Content/Environment/Materials/M_VegCard_Master.uasset` | 重建（103 节点，0 Custom）：TwoSidedFoliage + SubsurfaceColor + up 法线 + 逐实例色调 |
| `Source/FactoryGame/Private/FactoryVegetationScatter.cpp` | 卡片桶 `NumCustomDataFloats=2`；逐实例亮度/色相（位置哈希）；`[E2dVEG]` 日志 |
| `Source/FactoryGame/Private/FactorySceneLighting.cpp` | 太阳色温去饱和；twilight 雾/方向雾权重；雾密度；黄金曝光/饱和/对比/色相增益；黄昏压曝光；正午曝光 −0.5→−0.1 EV；moonlit −25→−30；`world.look` 新键；`world.e2d.run` 驱动（含 perf p50/p95 + ProfileGPU） |
| `Source/FactoryGame/Public/FactorySceneLighting.h` | `TwilightExposureEV/TwilightSaturation/TwilightContrast/TwilightFogWeight/TwilightDirWeight/SunTempSaturation/TwilightColorGain/DuskExposureEV` + `LastAppliedTwilight*` |
| `Tools/art/make_vegcard_master_e2d.py` | 母材质确定性重建 |
| `Tools/art/_e3_color_stats.py` | 天空/地面 mean RGB、HSV 饱和、亮度分位 |
| `Tools/art/_e2d_card_stats.py` | 卡片遮罩 vs 相邻地面亮度差量具（pair / roi） |
| `Tools/art/_e2d_probe.py` | 母材质 / MI / 平面网格 / 几何层材质只读探针 |

---

## 9. 遗留

1. **P1-1 POI 石柱偏亮**：柱体是 `SM_Prop_RuinedPillar`（`FactorySceneContentView.cpp` 挂载，不在本阶段
   写权限内），需要下一阶段在挂载处换材质实例或降自发光；本阶段没有可写路径。
2. **P1-2 impostor 与近景树色相一致性**：未开始（`M_VegCard_Impostor` 是 Unlit 4 视图 impostor，
   需要与 `MI_Bark_LeafPlaceholder` 的 hue 对齐后再做）。
3. **卡片在 30 m 处中位亮度 −21.9 %**（仍在 ±30 % 内）：远距离 mip 平均把卡片压暗一点，
   可选后续给远景卡片加 `AlphaScale`/亮度补偿。
4. `world.e2d.run` 是阶段工具（`FactorySceneLighting.cpp` 末尾），下阶段若不再需要可以整块删除；
   删除前请保留 `world.look` 的 6 个新键（它们只改参数，不引依赖）。
5. 夜间 19.9 h 的画面偏暗（地面中位 0.02）：这是 moonlit cubemap 的物理量级，如果后面要
   「月光可读」可以抬 `NightExposureBoostEV` 或 `MoonLightIntensity`，属调色范畴，本阶段未动。

### 复现命令

```bat
rem 母材质（改完需重启游戏进程）
"D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" E:\gameset\World.uproject ^
  -run=pythonscript -script=E:\gameset\Tools\art\make_vegcard_master_e2d.py ^
  -unattended -nosplash -stdout -abslog=E:\gameset\build\e2d\material.log

rem 编译
call "D:\ue\UE_5.8\Engine\Build\BatchFiles\Build.bat" WorldEditor Win64 Development ^
  -Project="E:\gameset\World.uproject" -WaitMutex -FromMsBuild -NoUBA

rem 调色 5 张 + 帧时间（同一进程，落 build/e2d/）
"D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe" E:\gameset\World.uproject -game ^
  -RenderOffscreen -ForceRes -ResX=1920 -ResY=1080 -nosplash -nosound -unattended ^
  -ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.e2d.run tod 88 -659 35"

rem 草地 2/10/30 m 对图（植被开/关）
... -ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.e2d.run grass 88 -659 35"

rem 统计
python Tools\art\_e3_color_stats.py --dir build\e2d
python Tools\art\_e2d_card_stats.py pair --on build\e2d\grass_2m_fixed.png ^
  --off build\e2d\grass_2m_noveg.png --before build\e2d\grass_2m_before.png
```
