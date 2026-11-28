# Tools/perf —— 性能旋钮与 A/B 手册（turn 52）

> 目的：把「优化还是不行」变成**可以读的一行日志**，再把每个旋钮的成本/画质取舍写清楚，
> 让每一次 A/B 都只动一个变量。
>
> 相关代码：`Source/FactoryGame/Private/FactorySettings.cpp`
> （`PerfPresets` / `ApplyPerformancePreset()` / `PerfTelemetryTick()` / `StartPerfTelemetry()`）。
> 符号自检：`python Tools/perf/verify_engine_symbols.py`（见 §7）。

---

## 0. 30 秒版

1. 启动游戏时带 `-log`，然后在日志里 `grep "\[PERF\]"`（`Saved/Logs/World.log`）。
2. 每 2 s 一行：

   ```
   [PERF] fps=58.7 frame_ms=17.04 game_ms=15.92 render_ms=9.31 drawcalls=2413 prims=3821044 vram_mb=3907
   ```

3. 三个数就能定性：

   | 现象 | 结论 | 先看哪一节 |
   | --- | --- | --- |
   | `game_ms` ≈ `frame_ms` | CPU 卡：植被流送 / 地形跨块 / GC / 蓝图 | §4.1 §4.2 |
   | `render_ms` ≈ `frame_ms` | 渲染提交卡：drawcalls / 阴影 / 后处理 | §4.4 §4.5 |
   | 两者都明显小于 `frame_ms` | GPU 卡：体积云 / Lumen / 阴影贴图 / 分辨率 | §4.3 §4.4 §4.6 |

4. 先只换档，别急着改单项：`world.perf.preset 0` / `1` / `2`（默认 **2 = 性能**）。

---

## 1. `[PERF]` 帧成本行

### 1.1 格式

```
[PERF] fps=<x.x> frame_ms=<x.x> game_ms=<x.x> render_ms=<x.x> drawcalls=<n> prims=<n> vram_mb=<n>
```

- 默认每 **2.0 s** 一条，`Display` 级，落在 `Saved/Logs/World.log`，不进 HUD、不需要 `stat unit`。
- 开关与周期：`world.perf.log 0`（关）、`world.perf.interval 0.5`（0.5 s 一条，最小 0.5）。
- 启动时会先打一行 `[PERF] telemetry on: ...`，确认它挂上了。

### 1.2 每个字段从哪来（全部是引擎全局量，不依赖 `stat unit` 开着）

| 字段 | 来源 | 头文件 |
| --- | --- | --- |
| `fps` / `frame_ms` | `GAverageFPS` / `GAverageMS`（引擎 0.1 系数指数平滑；读不到时退回 `FApp::GetDeltaTime()`） | `ENGINE_API` 全局量，5.8 无头文件声明，`Engine/Private/UnrealEngine.cpp` |
| `game_ms` | `FPlatformTime::ToMilliseconds(GGameThreadTime)` | `RenderCore/Public/RenderTimer.h` |
| `render_ms` | `FPlatformTime::ToMilliseconds(GRenderThreadTime)` | 同上 |
| `drawcalls` | `GNumDrawCallsRHI[0]` | `RHI/Public/RHIStats.h` |
| `prims` | `GNumPrimitivesDrawnRHI[0]` | 同上 |
| `vram_mb` | `RHIGetGPUUsage(0).CurrentProcessMemoryUsage`（需 `GRHISupportsGPUUsage`） | `RHI/Public/DynamicRHI.h` + `RHIGlobals.h` |

> 这套数和 `stat unit` 画在屏幕上的是**同一批计数器**，所以现场的「VRAM 峰值 ~4218 MiB」
> 与这里的 `vram_mb` 同量纲、可直接对比；区别只在于它不需要把 `stat unit` 开到屏幕上
> （`FStatUnitData` 只有它自己在绘制时才更新）。

### 1.3 读的时候注意

- **PIE / 编辑器**：这些是编辑器进程的帧，含编辑器视口；绝对值比打包版差，但 A/B 对比仍然有效。
- **打包 Shipping**：引擎不累加 GPU 统计，`drawcalls/prims/vram_mb` 会是 `0`；`fps/frame_ms/game_ms/render_ms` 仍然有效。
- 头 1–2 s 会被纹理池 / TSR 历史 / Lumen 预热污染，所以遥测自己延迟 1 s 才开始；A/B 时也请丢掉开头 2 s。
- `game_ms` 是**游戏线程占用**，不含等待渲染线程的时间；和 `frame_ms` 相等通常意味着游戏线程是瓶颈。

---

## 2. 预设表：`world.perf.preset`（0 画质 / 1 平衡 / 2 性能，默认 2）

一条 `world.perf.preset <n>` 会整组重写下列 cvar，并打一行
`[PERF] preset=<n> lumen=<on/off> clouds=<采样数> shadows=<vsm/csm> cascades=<n> screen_cap=<%> pool=<MB> gi=<0|1|2> refl=<0|1|2> ao=<0|1> aniso=<n> vegbudget_ms=<x.x> (原因)`。

| 旋钮 / cvar | 0 画质 | 1 平衡 | **2 性能（默认）** | 成本 ↔ 画质取舍 |
| --- | --- | --- | --- | --- |
| `r.DynamicGlobalIlluminationMethod` | 1 Lumen | 1 Lumen | **2 SSGI** | Lumen GI 是本项目最贵的一档（多 pass + 距离场追踪）。SSGI 是屏幕空间近似：漏光、远处不自发光，但便宜很多 |
| `r.ReflectionMethod` | 1 Lumen | 1 Lumen | **2 SSR** | Lumen 反射与 GI 共用追踪成本；SSR 只有屏内信息，水面/玻璃边缘会断 |
| `r.Lumen.Reflections.Allow` | 1 | 0 | 0 | 0 直接不跑 Lumen 反射 pass（turn 51 就发现这是最大单项之一） |
| `r.Shadow.Virtual.Enable` | 1 VSM | 1 VSM | **0 CSM** | VSM 阴影更准更软，但每个受光几何都要进 VSM 页表；CSM 是 S10.1/S30 的旧观感 |
| `r.Shadow.CSM.MaxCascades` | 4 | 3 | **2** | 级数决定远景阴影精度：2 级在 ~80 m 外就开始糊 |
| `r.Shadow.MaxCSMResolution` | 2048 | 2048 | **1024** | 只在 VSM 关掉时生效；降到 1024 省显存带宽，代价是阴影毛边 |
| `r.Shadow.Virtual.ResolutionLodBiasDirectional` | 0.0 | 0.5 | **0.7** | 越大越粗越省；0.7 = 只渲染需要的页（远景阴影会「长出来」） |
| `r.VolumetricCloud.ViewRaySampleMaxCount` | 128 | 64 | **32** | raymarch 成本近似线性。低于 64 时地平线方向会出现颗粒/拖尾（turn 48/51 的结论：64 可用，32 只在性能档） |
| `r.VolumetricCloud.SampleMinCount` | 4 | 4 | 4 | 薄云的最小采样，压低会闪；默认不动 |
| `r.VolumetricCloud.ReflectionRaySampleMaxCount` | 32 | 16 | **8** | 只有水面/反射里能看见 |
| `r.AmbientOcclusion.Method` | 1 GTAO | 0 SSAO | **0 SSAO** | GTAO 更干净但更贵；SSGI 模式下 SSAO 足够 |
| `r.AmbientOcclusionLevels` | -1 自动 | 1 | **1** | 0 = 关 AO（画面会「塌」），-1 = 按画质组决定 |
| `r.MaxAnisotropy` | 8 | 4 | **2** | 地面大面积贴图靠它保持斜视清晰；2 在 4K 下地砖会糊 |
| `r.Streaming.PoolSize` | 1000 MB | 850 MB | **700 MB** | 纹理池上限。**不要超过 1000**（S-mem：2560 是回归）。现场峰 4218/8192 MiB，VRAM 现在**不是**瓶颈，这条主要是给小显存机器留余量；A/B 里若发现远景掉 mip 或流送引起的卡顿，`r.Streaming.PoolSize 1000` 回退 |
| `r.ScreenPercentage`（上限，非直写） | 100% | 85% | **67%** | 走 `ApplyQuality`，与 W6 的 6 GB VRAM 预算取 `Min`；实际值还会受画质档（60/80/100）与 4K 截断影响 |
| `world.w1.vegbudget` | 4.0 ms | 2.0 ms | **1.0 ms** | 每帧植被流送时间预算；越小越不卡，但远处植被出现更慢（pop-in） |

补充说明：

- **关于 `r.SSGI`**：UE 5.8 里**没有** `r.SSGI.Enable`（全引擎 grep 确认），SSGI 的开关就是
  `r.DynamicGlobalIlluminationMethod 2`；`r.SSGI.Quality` 在 5.8 的 help 里标了 `[DEPRECATED]`
  （`ScreenSpaceRayTracing.cpp`），写了不生效，所以预设不碰它。AO 兜底用
  `r.AmbientOcclusion.Method`/`r.AmbientOcclusionLevels`。
- **关于 `r.Shadow.Virtual.*`**：预设只写两个真正影响成本的：
  `r.Shadow.Virtual.Enable`（开关）与 `r.Shadow.Virtual.ResolutionLodBiasDirectional`（页分辨率）。
  默认 ini 里的 `r.Shadow.Virtual.SMRT.RayCountDirectional=4` 不动（SMRT 光线数，改动观感变化大）。
- **体积云彻底关闭**：只有 `world.perf.preset 2` **且** `world.perf.clouds 0` 才会 `r.VolumetricCloud 0`。
  其它档位下 `world.perf.clouds 0` 不生效（避免「我以为关了其实没关」）。
  不动画质档只想关云：`world.atmos clouds 0`（`AFactorySceneLighting` 的开关，日志在 `[E3][ATMOS]`）。
- **优先级**：预设用 `ECVF_SetByCode`（0x0E）写入，因为默认 ini 的 `[SystemSettings]`
  是 `ECVF_SetBySystemSettingsIni`（0x05）、画质组是 `ECVF_SetByScalability`（0x02），
  都比 `ECVF_SetByGameSetting`（0x03）高（`ConsoleManager.cpp` 的 `CanChange`：`NewPri >= OldPri` 才生效）。
  想临时压过预设：**直接在控制台输 cvar**（`ECVF_SetByConsole` = 0x10，最高）。
  这一条**在本会话内就归控制台了**——之后预设整组重写也改不动它（0x0E < 0x10），
  这正是 A/B 想要的行为；要交还给预设，重开进程即可。
- **与 S33 光照档位的关系**：`ApplyRuntime()` 里顺序是 `ApplyGIMode()` → `ApplyPerformancePreset()`，
  所以 preset 2 会盖掉设置页里选的 Lumen/RTGI（这是性能档的本意）。日志里
  `[S33] lighting tier=...` 与 `[PERF] preset=2 ... lumen=off` 会成对出现。
  要 Lumen 观感：`world.perf.preset 1`。

---

## 3. 项目自有旋钮（不在预设里，但值得 A/B）

### 3.1 植被流送（`FactoryVegetationScatter.cpp` 注册，本 turn 只通过 cvar 调）

| cvar | 默认 | 含义 | 取舍 |
| --- | --- | --- | --- |
| `world.w1.vegbudget` | 2.0 ms（预设 2 → 1.0） | 每帧植被流送时间预算；`0` = 只受 `vegchunks` 限制 | 越小越不卡、pop-in 越明显 |
| `world.w1.vegchunks` | 1 | 每帧最多构建几个 64 m 植被块（下限 1） | 1 已经是最省；**不要设 0**（会被夹到 1） |
| `world.w1.vegslice` | 100000 | 每次 pump 处理多少个候选点（≈ 整块） | 降到 1500–3000 会把「一块 15–19 ms」摊到十几帧，但 turn 38 实测**切片更慢**（总时间变长）；只在必须消除卡顿时用 |
| `world.w1.grassshadow` | 1 | 0–12 m 几何草是否投影 | 关掉能把植被增量从 +3.0 ms 压到 +1.1 ms（作者实测） |
| `world.w1.grassdensity` | 1.0 | 几何草密度倍率 | 0.5 = 半量，观感折损可见 |
| `world.w1.flowerdensity` | 1.0 | 花密度倍率 | 0 = 无花 |
| `world.veg.scatter 0` | 命令 | 整株植被开/关（E2b 的 A/B 开关） | 用来量「植被总共值多少 ms」 |

**本次的降本做法**：没有改 `FactoryVegetationScatter.*`（另一个 agent 拥有），
只在预设里把 `world.w1.vegbudget` 写成 4.0 / 2.0 / 1.0 ms。
这是唯一「不动那块代码也能降 CPU」的旋钮；配合 `vegchunks 1` 已经是当前设计的下限。

### 3.2 地形流送（`FactoryTerrainMesh.cpp` 注册）

| cvar | 默认 | 含义 | 取舍 |
| --- | --- | --- | --- |
| `world.terrain.nearsync` | 1 | 1 = 近景块同步 BuildGrid；0 = worker 构建 + 预算上传 | 1 的单块延迟低但会顶帧；0 更平滑，代价是近景地形「慢半拍」 |
| `world.terrain.lod.rebase` | 4096 m | 玩家离开多远才整体重锚远场 LOD（米） | 越小重锚越频繁（每次都是一次尖峰）；turn 51 已改成 4096 = 基本不重锚 |
| `world.terrain.window` | 5 | 近景窗口半径（块） | 减小会看见边界 |
| `world.terrain.lod` | 1 | 远场 LOD 场总开关 | 0 = 退回 S24 的远景平板 |
| `world.terrain.lod.farstep` | 32 m | 远场步长 | 越大越省、远山越块状 |
| `world.terrain.nearcollision` | 1 | 近景 3×3 复杂碰撞 | 0 = 只做归因实验（会掉到地面下） |

### 3.3 天空 / 大气

| 开关 | 含义 |
| --- | --- |
| `world.atmos clouds 0` | 关体积云（`AFactorySceneLighting::SetCloudEnabled`），保留雾与天光 |
| `world.atmos fog 0` | 关体积雾 |
| `world.look.sky.keepclouds 0` | 合上云层（GoodSky 穹顶接管），与预设的 `world.perf.clouds` 互不覆盖 |
| `world.look.sky.mode <n>` | 天空模式（0 关 / 1 GoodSky …） |

---

## 4. A/B 配方（可以直接粘）

> 纪律：**一次只改一个**；同一机位、同一时刻（`world.atmos` 不动、太阳不动）；
> 每个条件跑 **3 次 × 10 s**，取 `frame_ms` / `game_ms` / `render_ms` 的中位数，
> 并记 `vram_mb` 峰值。改完记得 `world.perf.preset 2` 复位。

### 4.1 植被流送卡顿块（最可能的 CPU 尖峰）

```
world.perf.preset 2
world.w1.vegbudget 1.0      # 预设 2 已经是 1.0；显式写一遍便于日志对照
world.w1.vegchunks 1
# 对照 A：时间预算减半
world.w1.vegbudget 0.5
# 对照 B：把「一整块」切片（turn 38 说更慢，但能消尖峰）
world.w1.vegslice 2000
# 对照 C：量上限（植被总共值多少）
world.veg.scatter 0
```

判据：`game_ms` 的**峰值**（不是均值）是否跟着 `vegchunks/vegbudget` 变。
`[PERF]` 是 2 s 均值，尖峰看 `frame_ms` 与 `game_ms` 的比值，或临时 `world.perf.interval 0.5`。

### 4.2 地形跨块

```
world.terrain.nearsync 0        # worker 构建 + 预算上传
world.terrain.lod.rebase 8192   # 更少重锚（默认 4096）
world.terrain.perf 1 6 0        # S45 自带的采样：1 s 预热 + 6 s 窗口，打 p50/p95/max
```

### 4.3 体积云

```
world.perf.preset 2
world.perf.clouds 0             # 真关（预设 2 下才生效）→ r.VolumetricCloud 0
r.VolumetricCloud.ViewRaySampleMaxCount 32
r.VolumetricCloud.ViewRaySampleMaxCount 16   # 更省，颗粒明显
world.atmos clouds 0            # 等价但走光照 actor（不依赖预设档位）
```

### 4.4 Lumen / GI / 阴影

```
world.perf.preset 1                 # Lumen GI + VSM
world.perf.preset 2                 # SSGI + CSM
r.Lumen.Reflections.Allow 0         # 只关 Lumen 反射（turn 51 的单项）
r.DynamicGlobalIlluminationMethod 0 # 完全关 GI（最省，画面最平）
r.Shadow.Virtual.Enable 0           # VSM → CSM
r.Shadow.CSM.MaxCascades 2
```

### 4.5 drawcalls / prims

```
r.Shadow.MaxCSMResolution 1024
world.terrain.lod 0                 # 远场退回平板（drawcall 与三角数都降）
world.w1.grassshadow 0
```

看 `drawcalls` 与 `prims` 两列的变化：`prims` 千万级时 GPU 顶点/光栅压力大，
`drawcalls` 两千级以上时 CPU 提交压力大。

### 4.6 分辨率 / TSR / VRAM

```
world.perf.preset 2
r.ScreenPercentage 67           # 预设给的上限；手动写会被 ApplyQuality 覆盖，仅作对照
r.TSR.Resurrection 0
r.TSR.ReprojectionField 0
r.Streaming.PoolSize 700
stat unit                       # 需要屏幕数字时再开（本手册默认不需要）
```

> `r.ScreenPercentage` 归 `ApplyQuality` 所有（含 W6 的「4K 输出内部 ≤ 2560×1440」预算）。
> 控制台手写的值优先级更高（0x10 > 0x03），本会话内 `ApplyQuality` 再也改不动它——
> 手写值既不会被预设盖掉、也不会被画质档修正，量完请重开进程或用 `world.perf.preset` 换档。

---

## 5. 记录模板

| 条件 | `frame_ms` 中位 | `frame_ms` max | `game_ms` | `render_ms` | `drawcalls` | `prims` | `vram_mb` 峰 | 观感备注 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| preset 2（基线） | | | | | | | | |
| preset 1 | | | | | | | | |
| preset 0 | | | | | | | | |
| + `vegslice 2000` | | | | | | | | |

采集办法（PowerShell，跑完一次 10 s 窗口后）：

```powershell
Select-String -Path "$env:LOCALAPPDATA\..\..\Saved\Logs\World.log" -Pattern '\[PERF\] fps=' |
  Select-Object -Last 5
```

或直接用 §7 的自检脚本旁边放一条 `grep`：

```bash
grep -h "\[PERF\] fps=" Saved/Logs/World.log | tail -20
```

---

## 6. 已知限制 / 坑

1. **优先级**：预设写 `ECVF_SetByCode`。ini（`[SystemSettings]`，0x05）与画质组（0x02）都压不过它；
   临时压过它只能在控制台手输（0x10），而那一条 cvar 本会话内就归控制台了。
   所以「改 ini 没反应」是预期行为，不是 bug。
2. **preset 2 会盖掉 S33 光照档位**（Lumen→SSGI）。这是性能档的本意；日志成对出现
   `[S33] lighting tier=...` + `[PERF] preset=2 ... lumen=off`。要 Lumen 用 preset 1。
3. **改画质档会重跑预设**（`ApplyRuntimeDiff` 里 Quality/GIMode 变化时重申），所以设置页
   切「低/中/高」会同时改一次 GI/阴影/纹理池，日志里会看到新的 `[PERF]` 行。
4. **`world.w1.vegslice` 默认 100000（整块）是有意的**：turn 38 实测切片更慢。只在必须消尖峰时降。
5. **Shipping 下 GPU 统计为 0**（`drawcalls/prims/vram_mb`），帧时间仍有效。
6. **PIE 数字含编辑器开销**，只适合 A/B 对比，不能当绝对性能承诺。
7. **`r.RayTracing` 是 `ECVF_ReadOnly`**，只能在 ini / 进程启动时设置，运行时改不了（S33 的结论）。

---

## 7. 符号自检（不编译也能验）

```bash
python Tools/perf/verify_engine_symbols.py                       # 自动找引擎
python Tools/perf/verify_engine_symbols.py --engine-root D:/ue/UE_5.8
```

它逐个检查本 turn 用到的引擎符号 / cvar 是否真实存在于引擎源码与本工程源码里
（`GAverageFPS`、`GGameThreadTime`、`GNumDrawCallsRHI`、`RHIGetGPUUsage`、
`FTSTicker::AddTicker`、`FConsoleVariableDelegate`，以及全部 `r.*` / `world.*` cvar 名），
用来在没有编译窗口时排除「名字写错了」这一类风险。
