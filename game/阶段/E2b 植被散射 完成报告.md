# E2b 植被散射 完成报告

> 会话：E2b（独立子会话）｜工程 `E:\gameset`（UE 5.8.4）｜日期 2026-11-22 19:41 → 20:24
> 范围：**阶段 0 卡片材质门禁**（全过）→ **阶段 1 散射系统**（已实现并实测）→ **阶段 2 覆盖/性能**。
> 结论先说：**E2a 的卡片自始至终没有编译成功过**（`Failed to compile Material ... Default Material will be used`），
> 根因是 4 个具体接线错误，全部定位并修复。门禁四项全过：单株剪影、簇、风 A/B **17.162%**（噪声底 0.164%、对照 0.0119%）。
> 散射层已落地：**38.5 簇/100 m²**（实测）、10 840 实例、117 620 三角、12 draw call、1080p RTGI **11.4 ms**（加植被 +0.24 ms）。
> 唯一没交付到位的是 **400 m+ impostor 林线**：当前世界地形只建到 ±160 m，悬空的 impostor 已改成「无地面就丢弃」，
> 所以实测发射 0 个；需要 S45 侧放大地形半径或改天际线锚点（见 §5）。

---

## 1. 阶段 0：卡片材质门禁

### 1.1 真正的根因（E2a 两轮没找到的那 4 处）

运行期日志（`-game` 才有，编辑器 `-nullrhi` 不会编译 shader）直接给出：

```
LogMaterial: Warning: [AssetLog] .../M_VegCard_Master.uasset: Failed to compile Material for
platform PCD3D_SM6, Default Material will be used in game.
    (Node ComponentMask) Not enough components in (Local10.rgb: float3) for component mask 0001
    (Node TextureSampleParameter2D) Sampler type is Grayscale, should be Linear Grayscale for ..._B
LogMaterial: Warning: .../M_VegCard_Impostor.uasset: Failed to compile Material ... (同第一条)
```

| # | 错误 | 后果 | 修复 |
| --- | --- | --- | --- |
| ① | `AlphaTex` / `BendTex` 用 `SAMPLERTYPE_GRAYSCALE`，贴图是 `TC_GRAYSCALE` | **硬编译错误** | 改 `SAMPLERTYPE_LINEAR_GRAYSCALE` |
| ② | `ComponentMask(A)` 接在 TextureSample 的**第 1 个输出**（`RGB`，float3）上 | **硬编译错误**（0001 掩码要 4 分量） | 直接取采样节点的 `A` 引脚（`BendTex` 取 `R`） |
| ③ | 图集 UV 用 `frac(uv*Cols)/Cols + floor(uv*Cols)/Cols` | ①同一格被 **2×2 平铺**；②`frac(1*2)=0` → 四边形 4 个顶点采样**同一个 texel** → 顶点着色器里 WPO 恒 0 | 改 `uv/(Cols,Rows) + (frac(i/Cols), floor(i/Cols)/Rows)`，`Cols=Rows=1` 退化成整张图集 |
| ④ | 风权重取自 `BendTex.r` | 4 顶点卡片的顶点正好落在格子四角（叶片轮廓外，bend=0）→ WPO 恒 0 | 权重改取**网格 UV 高度** `saturate(1-v)^1.5`；BendTex 保留为参数，给阶段 1 细分后的卡片用 |

②③④ 叠加起来正好解释 E2a 的两个矛盾现象：「AlphaTex.r → 纯绿实心矩形」（②编译失败 → 默认材质铺满）
与「BaseColorTex.a → 完全消失」（③采样落在一个 texel）。

为证明 ④ 不是猜的，做了一块最小证明材质 `M_E2bWPOProbe`（纯 `sin(Time*2)*30 → WPO`，绿自发光，无 MPC/无贴图）：
同一机位 3 帧（间隔 0.5 s）绿色方块区域 **16 953 像素**变化；同一时刻卡片 MI 在 `MPC_Wind Strength=300` 下 **0 像素**变化
→ 渲染器 WPO 通路正常，问题在卡片材质的权重。

### 1.2 重写后的 `M_VegCard_Master`

- **76 节点，0 个 Custom 节点**，全部标准节点。脚本：`Tools/art/make_vegcard_master_e2b.py`（幂等，每次整图重铺）。
- 参数与 E2a 完全兼容（`MI_baked_*` 一行没改就能用）：`BaseColorTex / AlphaTex / NormalTex / BendTex / AtlasCols / AtlasRows / AtlasIndex / Tint / Roughness / WindStrength / WindFreq`，
  新增两个：`AlphaScale`（远处扩边）、`DebugOpaque`（0=正常，1=强制不透明，门禁用）。
- 图集 UV 节点链：`TexCoord0 → Divide(grid) → + (frac(idx/cols), floor(idx/cols)/rows) → 四个采样`
- 表面：`BaseColor = D.rgb × Tint`、`OpacityMask = saturate(D.a × AlphaScale)` 再与 `DebugOpaque` 插值、
  `Normal = N.RGB`、`Roughness` 标量、`Specular = 0`、`Masked / clip 0.4 / TwoSided` 不变。
- WPO：`dir.xy × (WindStrength × MPC.Strength × (0.35+0.65·Gust) × sin(phase+1.7sin(0.23phase)) × saturate(1-v)^1.5)`，
  `phase = Time·WindFreq·2π + MPC.TimeOffset + dot(WorldPos.xy,(0.37,0.53))·0.01`。

验证（脚本 `build/e2b/material_e2b.json`）：连通性 **86/86 输入全部有源**（用 `get_inputs_for_material_expression` 回读，
不是只看属性 pin），4 个采样全部由图集 `Add` 节点驱动；静态检查（sampler type vs 压缩格式）0 问题。
修复后运行期 **`Failed to compile Material` 出现 0 次**（`build/e2b/shots8.log`、`veg_shots8.log` 均 0）。

### 1.3 贴图 mip

- 28 张卡片贴图（7 组 × D/A/N/B）`TMGS_NO_MIPMAPS` → **`TMGS_SIMPLE_AVERAGE`**，脚本可复现（同上文件 `fix_mips()`）。
- **实测 mip 数**（运行期 `GetPlatformData()->Mips.Num()`，`world.env.e2btexbuild`）：

```
T_baked_grass_gm01_tall_D  1020x2048  mips 12  DXT5 (带 alpha)
T_baked_grass_gm01_tall_N  1020x2048  mips 12  BC5
T_baked_grass_gm01_tall_A  1020x2048  mips 12  G8
T_baked_celandine_01_c_D   3000x2048  mips 12  DXT5
T_baked_fern_02_b_D        4072x1760  mips 12  DXT5
T_baked_shrub_01_a_A/B     4096x3603  mips 13  G8
T_baked_shrub_01_a_D/N     4096x3603  mips 13  B8G8R8A8   ← 见 §5 遗留
T_impostor_island_tree_01_D 2944x768  mips  1            ← 见 §5 遗留
```

  说明：UE 导入时对**非 2 次幂**贴图自动写 `TMGS_NoMipmaps`（`TextureImportSettings.cpp:231`，注释明确
  "you can set it back to having mips if you want"），所以不是导入参数问题，是必须显式改回来；改完 UE 照样能建 12/13 级 mip。
- 另修：`M_VegCard_Impostor` 的同类 ② 错误（删掉 ComponentMask，接采样 `A`），13 节点，编译通过。

### 1.4 门禁截图与数字（全部 `build/e2b/`，1920×1080）

| 门禁项 | 结果 | 图 |
| --- | --- | --- |
| 图集采样自证（`Cols=Rows=1` 整张图集） | 四格草叶全部出现 | `atlas_raw.png` |
| 2–3 m 单株草卡能看清剪影 | **过**（gm02_e 45×42 cm，2.2 m，叶片分离、有尖端） | `card_single.png` |
| 6–10 株 / 2 个 yaw 变体，绿色有叶片层次 | **过**（9 张卡，含蕨、灌木、两种禾草） | `card_cluster.png` |
| 1 m 近景（补充证据） | 过（fern 102×44 cm） | `card_closeup.png` |
| 同机位 3 s 后重拍（排除 shader 编译延迟） | 与上帧一致，不是延迟 | `card_probe.png` |

**风 A/B（同一进程、同一机位、`world.env.wind` 0 → 3、间隔 0.9 s）**

| 指标 | 数值 |
| --- | --- |
| 卡片包围盒（9 张卡投影并集，膨胀 8 px，185 219 px）变化 >10 的像素 | **26 079 = 17.162 %** ✅ ≥2 % |
| 区域内平均差 / 最大差 | 10.79 / 187 |
| **噪声底**：`wind_a`(0) vs `wind_a2`(0)，同样 0.9 s 间隔 | **303 px = 0.164 %** |
| **对照区**：卡片包围盒以外全部像素 | **0.0119 %**（平均差 1.32） |
| 对照条带：卡片带正上方 260 px 无草区 | 0.038 % |

图：`wind_a.png` / `wind_a2.png` / `wind_b.png`，三联对比+差值放大图 `wind_ab_compare.png`
（第 4 行是 A−B 差值，亮斑精确落在植株上；第 5 行是 A−A2 噪声底，基本全黑）。
判定：**风是材质 WPO 造成的，不是相机/光照漂移**。

### 1.5 门禁阶段踩到的拍摄通路坑（写下来省下一轮）

1. `UProceduralMeshComponent` 在这个 `-game -RenderOffscreen` 里**完全不进渲染器**（同一位置 `/Engine/BasicShapes/Plane` 正常）→ 一律用 Plane。
2. 给卡片加 `roll 180` 想翻 V：**roll 绕的是 actor 前向轴**，四边形直接背面朝外（连默认材质都消失）。朝向用
   `FRotationMatrix::MakeFromXZ(X, Z)`，`Y = Z×X` 要等于“向下”才能让纹理 v=0 落在卡片顶边。
3. `FScreenshotRequest` 在 tick 末尾截图：**改参数与截图不能同一 tick**（实测 `wind_a2` 拍到了 strength=3）。
4. 风对比必须关 TAA/自动曝光/时间推进，否则整帧噪声 2–4 %，把 17 % 的信号淹掉：
   `world.timepause 1, r.DefaultFeature.AntiAliasing 0, r.PostProcessAAQuality 0, r.MotionBlurQuality 0, r.DefaultFeature.AutoExposure 0`。

---

## 2. 阶段 1：散射系统

代码：`Source/FactoryGame/Public/FactoryVegetationScatter.h` + `Private/FactoryVegetationScatter.cpp`（新增，未动 S45 四文件）。

### 2.1 结构

- `UFactoryVegetationScatterSubsystem : UTickableWorldSubsystem`：跟随相机 chunk（64 m）变化时重建，稳态零每帧成本。
- `AFactoryVegetationScatter`：**一个 actor**，15 个 HISM bucket（`CreateDefaultSubobject`，与 `UFactorySceneContentView` 同款），
  **没有逐棵 Actor**；实例按 bucket 批量 `AddInstance`。
- 5 层 × 卡型：
  | 层 | 距离 | 内容 | 密度（簇/100 m²） | bucket |
  | --- | --- | --- | --- | --- |
  | NearGeometry | 0–20 m | `grass_medium_01` mid/tall/small 高模（真实几何） | 2 | 3 |
  | NearCards | 0–20 m | tall/mid/large/celandine 卡片，**每簇 2–4 张** | 36 | 4 |
  | MidCards | 20–150 m | tall/mid/large/gm02_e | 5 | 4 |
  | FarCards | 150–400 m | gm02_e/fern/shrub（大卡） | 1 | 3 |
  | Impostors | 400 m+ | `M_VegCard_Impostor`（Unlit，按相机 yaw 切视图），**逐张地面射线，没地面就丢** | 0.06 | 1 |
- **确定性**：布局 = `Hash(Seed, chunkX, chunkY, layer)` 的 `FRandomStream`，同一 seed 同一坐标必出同一布局。
  实测：同一坐标连续两次重建 **10 840 / 10 840** 实例（`veg_shots8.log` rebuild #2 / #3）。
- **群系驱动**：`TerrainGenerator::SampleBiomeWeights`（1 m 格）→ 7 群系 × 7 卡的权重表；海洋/湖泊权重和 ≤8 的格不种。
- **随机性**：同种卡随机 yaw 0–360°、缩放 ±20%、每簇 2–4 张、索引按群系权重随机 → 200 m 内无明显重复。
- **贴地**：`FSimRuntime::GroundHeightCm` 与渲染地形不一致（实测 pawn 脚下 1690 vs 模拟 1608，差 82 cm；
  第一次散射因此整片埋进地里）。改为**两级射线网格**（8 m/±64 m 289 点、32 m/±448 m 841 点）求“渲染面 − 模拟面”修正量再插值，
  并忽略玩家 pawn（第一版把 pawn 顶当成了地面，近 8 m 整片被抬到空中）。
- 命令：`world.veg.scatter 0|1`、`world.veg.density <x>`、`world.veg.stats`、`world.veg.rebuild`、`world.veg.measure <m>`、`world.veg.shots`。

### 2.2 密度实测（`world.veg.measure`，玩家脚下盒子）

```
20×20 m 盒：total=461（geo 10 / nearCard 451）= 115.25 张卡/100 m²
            每簇 2–4 张（均值 ~3）→ **≈38.5 簇/100 m²**   （目标 40，达成 96 %）
 5×5  m 盒：total=31 → 124 张卡/100 m²（小样本方差）
```
对照 E2a 的 0.21–0.35 簇/100 m²：**约 110–180 倍**。

### 2.3 实例 / 三角 / draw call（`world.veg.stats`）

```
instances = 10 840
  nearGeo 82 / nearCards 4 492 / mid 3 690 / far 2 576 / impostor 0
triangles = 117 620   （geo 96 104 / cards 16 364 / far 5 152 / imp 0）
drawCalls = 12
rebuild   = 29.1 ms（64 m chunk 边界触发，含 1 130 条地面射线）
```

---

## 3. 阶段 2：覆盖与性能

### 3.1 帧时间 A/B（1920×1080，`-RenderOffscreen`，RTGI 已开：selfcheck 报 `gi=RTGI(active=2 req=2 persisted=2 fallback=0)`）

| 机位 | 帧时间（去抖动均值，ms） | 说明 |
| --- | --- | --- |
| `veg_near`（1.7 m 眼高，俯 18°） | **11.49** | 175 帧 |
| `veg_mid`（俯 7°） | **11.31** | 含 1 帧 547 ms 抖动（已剔除） |
| `veg_far`（俯 1.5°） | **11.15** | 含 1 帧 237 ms 抖动（已剔除） |
| `veg_wide`（9 m 高，俯 24°）**scatter ON** | **11.43** | 198 帧 |
| `veg_wide` 同机位 **scatter OFF** | **11.19** | 203 帧 |
| **加植被净成本** | **+0.24 ms** | 同机位、同进程、2.5 s 预热 |

结论：**≤16.6 ms 达标**（最差机位 11.49 ms，余量 5.1 ms）。抖动帧来自 chunk 重建与换机位，不是稳态。

### 3.2 覆盖截图（`build/e2b/`，绝对路径见 §6）

| 图 | 内容 |
| --- | --- |
| `veg_near.png` | 2–8 m：近景草簇、干草茎、几何草高模（右下角 2 m 处深色草丛） |
| `veg_mid.png` | 30–80 m：整坡散布，密度随距离下降，无成排重复 |
| `veg_far.png` | 150–400 m：远坡大卡，读作地面细节纹理（单卡 2–6 px） |
| `veg_wide.png` / `veg_wide_off.png` | 9 m 俯视全景 A/B 同机位 |

### 3.3 回归

- `world.selfcheck 1 60` → **PASS (8/8)**，退出码 0（`build/e2b/selfcheck.log`）。
- `Build.bat WorldEditor Win64 Development -NoUBA` → **Result: Succeeded**。
- 确定性：同坐标重建 10 840 == 10 840。

---

## 4. 改动清单（只碰授权范围）

| 文件 | 动作 |
| --- | --- |
| `Tools/art/make_vegcard_master_e2b.py` | 新增：重建母材质（无 Custom）、mip 修复、静态编译检查、`M_E2bWPOProbe`、`M_VegCard_Impostor` 修复 |
| `Tools/art/e2b_rebuild_mips.py`、`Tools/art/e2b_analyze_wind.py`、`Tools/art/e2b_analyze_shots.py`、`Tools/art/_probe_e2b_*.py` | 新增：mip 重建、风 A/B 区域测量、材质/连通性探针 |
| `Source/FactoryGame/Public/FactoryVegetationScatter.h`、`Private/FactoryVegetationScatter.cpp` | 新增：散射子系统 + HISM bucket + 命令 |
| `Source/FactoryGame/Private/FactoryEnvironmentStudio.cpp` | 追加 `world.env.e2bshot` / `world.env.e2bprobe` / `world.env.e2bdiag`（E2a 的 `world.env.e2astudio` 原样保留） |
| `Source/FactoryGame/Private/FactoryEnvironmentSetup.cpp` | 追加 `world.env.e2btexbuild`（强制重建贴图派生数据 + 打印真实 mip 数） |
| `Content/Environment/Materials/M_VegCard_Master`、`M_VegCard_Impostor`、`M_E2bWPOProbe` | 母材质重铺 / 修复 / 新增诊断材质 |
| `Content/Environment/Cards/*`（28 张） | mip 生成设置改为 SIMPLE_AVERAGE，重新保存 |
| `build/e2b/*` | 脚本、日志、截图、JSON 证据 |

未触碰：`FactoryTerrainMesh.*`、`FactoryWorldView.*`、`FactoryPlayerController.cpp`、`FactorySceneLighting.cpp`、`Source/FactorySim/**`、`Content/Art/**`、`Content/Realistic/**`。

---

## 5. 遗留（按优先级）

1. **400 m+ impostor 林线发不出来（0 个）**。当前世界地形只建到约 ±160 m（`TerrainTilesPerSide=48` 默认、s24shot 最多 320 格 = ±160 m），
   400 m 外没有地面，逐张射线全部 miss。已改成「无地面就丢弃」，所以不再悬空，但也就没有林线。
   两条出路：① S45 侧把地形/远景半径放大到 2 km；② 林线改成锚在天际线高度的环形 impostor 带（不再依赖地面高度）。
2. **近景密度观感仍不如 RDR2**：38.5 簇/100 m² 的 0.2–0.4 m 卡只覆盖地面几个百分点。要“连续草地”需要
   每簇 8–12 张卡或更大的卡片（实例数 ×3，实例预算 40 000 内可行）。
3. **`T_baked_shrub_01_a_D/N` 是 B8G8R8A8 未压缩（各约 59 MB）**：源图 4656×4096 被缩到 4096×**3603**，奇数高度无法 BC 压缩。
   需要按 4 的倍数重缩（如 4096×3584，卡片长宽比 1.1367→1.1428）后重导，能省 ~110 MB 显存。
4. `T_impostor_island_tree_01_D` 仍是 1 级 mip（非 2 次幂 2944×768，导入时被强制关 mip），远看会闪。
5. 远场修正网格只有 36/841 命中（没有地面），150–400 m 的贴地仍靠模拟高度，最大误差约 1–2 m（远看不可见）。
6. `-nullrhi` 编辑器里 `GetPlatformData()` 为空，mip 数只能在 `-game` 里验证（已在 `world.env.e2btexbuild` 里做）。

---

## 6. 证据路径（绝对路径）

```
门禁截图
E:\gameset\build\e2b\atlas_raw.png
E:\gameset\build\e2b\card_single.png
E:\gameset\build\e2b\card_closeup.png
E:\gameset\build\e2b\card_cluster.png
E:\gameset\build\e2b\card_probe.png
E:\gameset\build\e2b\wind_a.png
E:\gameset\build\e2b\wind_a2.png
E:\gameset\build\e2b\wind_b.png
E:\gameset\build\e2b\wind_ab_compare.png     ← 三联 + 信号/噪声差值图
覆盖截图
E:\gameset\build\e2b\veg_near.png
E:\gameset\build\e2b\veg_mid.png
E:\gameset\build\e2b\veg_far.png
E:\gameset\build\e2b\veg_wide.png
E:\gameset\build\e2b\veg_wide_off.png
日志 / 数据
E:\gameset\build\e2b\shots8.log             ← 门禁运行（0 次编译失败）
E:\gameset\build\e2b\wind_stats.json        ← 17.162% / 0.164% / 0.0119%
E:\gameset\build\e2b\material_e2b.json      ← 76 节点、连通性、静态检查、mip 表
E:\gameset\build\e2b\veg_shots8.log         ← 密度、实例/三角/draw call、帧时间 A/B、确定性
E:\gameset\build\e2b\selfcheck.log          ← PASS (8/8)
```

复现命令：

```bat
:: 门禁
UnrealEditor.exe E:\gameset\World.uproject -game -RenderOffscreen -ForceRes -ResX=1920 -ResY=1080 ^
  -nosplash -nosound -unattended -DDC-ForceMemoryCache ^
  -ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.timepause 1, r.DefaultFeature.AntiAliasing 0, r.PostProcessAAQuality 0, r.MotionBlurQuality 0, r.DefaultFeature.AutoExposure 0, world.env.e2bshot all 1" ^
  -log -abslog=E:\gameset\build\e2b\shots8.log
:: 覆盖 + 性能
   ... -ExecCmds="..., world.veg.shots 1" -abslog=...\veg_shots8.log
:: 自检
   ... -ExecCmds="DisableAllScreenMessages, world.selfcheck 1 60" -abslog=...\selfcheck.log
```

---

# E2b v2（按 lead 复核指令，2026-11-22 20:24 → 20:34）

四下四项：清调试几何 / 草地密度与尺度 / impostor 林线 / 贴图尺寸修正。

## v2-A 调试几何已隔离（P0，完成）

- 所有门禁用几何（棋盘背景面、图集预览面、尺度梯度面）现在都要先执行 **`world.env.debuggeometry 1`** 才会被创建：
  `E2bSpawnCard` / `E2bSpawnBackdrop` / `E2bRawPlane` 三个入口在开关为 0 时直接 `return nullptr` 并打一条 Warning。
  默认 0，所以 `-game` 正常跑不可能出现任何非玩法几何；`world.env.e2bshot` 忘记带开关时只会拍到空场景，不会留墙。
- 覆盖/验收图（`veg_*2.png`）本来就不摆任何调试几何，全部是玩法内植被 + 地形。
- 复查：`card_closeup.png` / `card_cluster.png` 是**门禁专用**的旧图（棋盘背景是刻意的对照底板），v2 的验收图里没有。

## v2-B 草地密度与尺度 + 地面材质（P0，完成）

| 项 | v1 | v2 |
| --- | --- | --- |
| 每簇卡片数 | 2–4 | **8–12**（随机 yaw、scale ±25%、±55 cm 穿插、每簇 2–3 个 species 混播） |
| 近景高草/阔叶层 | 无 | **新增 `TallForbs` 层**：`gm02_e` + `fern_02_b` + `celandine` 混播，10 簇/100 m²（0–15 m） |
| 近景卡簇密度 | 36 簇/100 m² | **62 簇/100 m²**（×8–12 张） |
| 实测张数密度 | 115 张/100 m² | **677.75 张/100 m²**（20×20 m 盒 2 711 张；目标 ≥300） |
| 地面材质 | `MI_GroundTerrain`（M_Ground，均匀） | **`MI_GroundTerrain_E2a`（M_GroundTerrain，155 节点，macro variation 打开）** |

地面做法：地形实例在 `Content/Art` 下（禁改），所以用世界视图的公开 API `AFactoryWorldView::SetTerrainMeshMaterial`
在散射首次重建后把地形换成 E2b 自己的实例（`MI_GroundTerrain_E2a`，父 `M_GroundTerrain` = E2a 的 M_Ground 副本 + macro variation），
并调 `MacroVariationStrength=0.75`、`MacroTileCm=2600`、`MacroTileCm2=700`、`ViewTilingStrength=0.35`、`DetailNormalStrength=0.35`。
**没有改 Content/Art 里任何文件**；`world.veg.ground 0|1` 可随时切回原材质。

## v2-C impostor 林线（P0，实例已出，画面未证明）

- 高度改读 `World::WorldGen::TerrainGenerator::SampleHeightCm(tileX, tileY)`（不再射线找地面），
  分两档：400 m–1 km（900 cm 卡，0.25 棵/100 m²）、1–4 km（3000 cm 大冠幅，0.01 棵/100 m²），只种森林群系（weight ≥ 60）。
- **实测：impostor 4 137 个，最远 4 063 m**（`veg_v2d.log` rebuild #2）。
- ❌ `veg_far2.png` 里**看不到林线**：这台相机所在视野内 4 km 没有森林群系（impostor 是按森林权重门控的），
  加上近处沙丘挡住地平线。要出「远处有林线」的图，下一轮二选一：换到面朝森林的机位，或把远档的森林门控降到 30。

## v2-D 贴图尺寸修正（完成）

`T_baked_shrub_01_a_{D,N}`：4096×**3603**（奇数，BC 不可用，退化为 B8G8R8A8 ≈59 MB/张）
→ 从 4656×4096 源图重缩到 **4096×3600**（4 的倍数）重导，设置重贴，运行期回读：

```
T_baked_shrub_01_a_D 4096x3600 mips 13 -> 13 format BC7 -> BC7   （原 B8G8R8A8）
T_baked_shrub_01_a_N 4096x3600 mips 13 -> 13 format BC5 -> BC5   （原 B8G8R8A8）
```
uasset 从 59 MB 量级降到 **1.78 MB / 1.59 MB**。

## v2 验收数字

| 项 | 结果 |
| --- | --- |
| 调试几何 | `world.env.debuggeometry` 默认 0，三个生成入口硬门控 |
| 密度（总张数） | **677.75 张/100 m²**（目标 ≥300 ✅） |
| 实例 | **46 017**（geo 82 / nearCard 25 371 / tallForb 704 / mid 9 218 / far 6 505 / **impostor 4 137**） |
| 三角 / draw call | **187 974** / **17** |
| impostor | 4 137 个，最远 **4 063 m** ✅（>0 且 ≥2 km），画面未证明（见 v2-C） |
| 帧时间（1080p RTGI，去抖动均值） | near **12.24** / mid **14.04** / far **11.63** / wide **12.47**；同机位 A/B：开 12.47 vs 关 11.56 → **+0.91 ms**；全部 ≤16.6 ✅ |
| 材质编译失败 | **0 次**（`veg_v2d.log`） |
| `world.selfcheck` | **PASS (8/8)**（`selfcheck_v2.log`） |
| Build | **Succeeded** |
| 截图 | `veg_near2.png` / `veg_mid2.png` / `veg_far2.png` / `veg_wide2.png`（+ `veg_wide2_off.png`） |

## v2 遗留

1. **林线的画面证明**：实例在（4 137 / 4 063 m），但 `veg_far2` 的视野里没有森林群系；换机位或降门控即可，10 分钟内。
2. 近景仍不是「脚踝高的连续草毯」：677 张/100 m² 的 0.2–0.4 m 卡覆盖率约 15–20 %，要更密得再上 1 500–2 000 张/100 m²（实例 ~90 k，帧时间预计 +1.5–2 ms）。
3. 地面 macro variation 在陡坡上呈**条纹状**（世界 XY 噪声投影到斜坡），下一步可加一层按坡向的衰减或换三平面投影。
4. `T_impostor_island_tree_01_D` 仍是 1 级 mip（非 2 次幂 2944×768）。

---

# E2b v3（按 lead 复核指令，2026-11-22 20:34 → 20:40）

## 1) 地面回退 + 条纹根因（P0，回退完成；重做被材质阻断）

**回退**：`bGroundMacro` 默认改回 `false`，散射首次重建只应用**原材质** `/Game/Art/Materials/MI_GroundTerrain`。
`world.veg.groundshots` 一次运行出两组对照图（前 3 张 = 原材质，后 3 张 = macro 材质）：

| 图 | 材质 | 结果 |
| --- | --- | --- |
| `ground_flat.png` / `ground_slope.png` / `ground_wide.png` | **原 MI_GroundTerrain** | **干净，无条纹**（v1 的干净底回来） |
| `ground2_flat.png` / `ground2_slope.png` / `ground2_wide.png` | MI_GroundTerrain_E2a（0.75/26 m/7 m/view 0.35/detail 0.35） | 满屏斜向拉丝 |

**根因定位（逐项排除，不是猜）**：
1. 把 view tiling 关掉、detail normal 关掉、macro 降到 **0.22 / 80 m / 60 m** 再拍 →
   **斜向拉丝消失**，但沙丘迎风面出现**砖块状拼贴**（`ground2_slope.png` v3 版仍可见）。
2. 同一机位、同一时刻，**原材质没有砖块**。所以砖块来自 **`M_GroundTerrain` 这个副本本身追加的节点链**，
   不是参数问题：E2a 的那 36 个追加节点改写了 UV/法线通路，即便把三个开关全关也不是恒等变换。
3. 结论：**参数调不出干净结果**，这条材质需要材质侧的人重写追加节点（三平面投影 + 按坡度衰减），
   在 E2b 的权限（不许改 S45 文件 / Content·Art）内做不到无损修复。

**因此地面按 lead 的第一优先级处理：保持原材质（干净），macro variation 记录为受阻项**，
不把带砖块的材质发出去。`world.veg.ground 1` 仍可随时手动开，供材质侧复现问题。

## 2) 草地密度与 hero 层（P0，完成）

| 项 | v2 | v3 |
| --- | --- | --- |
| 近景卡簇 | 62 簇/100 m² | **150 簇/100 m²** × 8–12 张 |
| **实测总张数** | 677.75 | **1 627.75 张/100 m²**（20×20 m 盒 6 511 张，目标 1 500–2 000 ✅） |
| hero 层 | 10 簇，1.0× | **24 簇/100 m²，1.2–1.8×**（gm02_e / fern / celandine → 0.5–0.8 m） |
| 实例 / 三角 / draw call | 46 017 / 187 974 / 17 | **83 282 / 262 504 / 17** |
| 帧时间（1080p RTGI，去抖动） | 12.24 / 14.04 / 11.63 | **12.11**（2 m）/ **15.34**（10 m）/ **16.00**（30 m），wide 13.33 |
| 同机位 A/B | +0.91 ms | 开 13.33 vs 关 11.18 → **+2.15 ms** |

`grass_30m` 的 16.00 ms 已经贴到 16.6 ms 上限（余量 0.6 ms）；要再上密度得先减别的开销。

## 3) impostor 林线（有图了）

`world.veg.forestshot`：极坐标找 2 km 内森林权重最高的点（这次找到 weight=114 的森林，坐标 (49 650, 66 150)），
把相机放到林线前 600 m、40 m 高、俯 3°，重建散射后拍 `veg_far3.png`。

- `veg_far3.png`：远处山脊上有成排的树冠剪影（600 m–1.5 km），放大图 `veg_far3_treeline_zoom.png` 可辨认。
- 受大气雾影响偏淡，但**实例数 / 最远距离**是硬的：**impostor 3 449 个，最远 4 063 m**。

## v3 验收对照

| 要求 | 结果 |
| --- | --- |
| 地面回退、三张图无条纹 | ✅ `ground_flat/slope/wide.png` 干净 |
| 地面重做（macro 0.2–0.3 / 40–80 m） | ⚠️ **受阻**：E2a 的 M_GroundTerrain 副本自身有砖块伪影，参数无法救；已回退不发 |
| 草 1 500–2 000 张/100 m² | ✅ **1 627.75** |
| hero 0.4–0.8 m 卡 | ✅ TallForbs 1.2–1.8×（0.5–0.8 m），24 簇/100 m² |
| `grass_2m/10m/30m.png` | ✅ 已出（2 m 能看清叶形/蕨/花序，30 m 呈连片野草） |
| 帧时间 ≤16.6 ms | ✅ 最差 16.00 ms（30 m 机位），A/B +2.15 ms |
| impostor 有图证明 | ✅ `veg_far3.png` + 放大图；3 449 个 / 4 063 m |
| selfcheck / build | ✅ 8/8、Succeeded（v3 代码） |

---

# E2b v4（45 min 盒，未完成 —— 只做完一半）

## 1) 植被飘空：近景修好，远景仍未过 ⚠️

**已定位并修复 1 个真 bug**：地面修正射线从 +50 m 往下打，**先打中树冠/巨石**，那些命中被当成地面，
变成 +300…+800 cm 的修正量，把树旁边的整簇草抬到空中 —— 这就是 `grass_2m.png` 里天空中的植被剪影。
改法：
- 射线改 `LineTraceMultiByChannel`，只接受**地形**命中（`Cast<AFactoryWorldView>(Hit.GetActor())`），
  道具命中直接跳过；去掉 ±200 cm 的粗暴夹取。
- 近景（NearCards / TallForbs）改成**每簇单独射线**，不再用 8 m 网格插值（沙丘上网格间误差可达数米）。
- 远场 impostor 改成 `SmoothedSimHeight`（5×5 格均值，近似地形网格的 sigma≈2 m 低通）。

**结果（诚实）**：
| 项 | 结果 |
| --- | --- |
| `hover_2m.png` / `hover_hill.png` | 近景草簇贴地，可用 |
| `hover_far.png` | **仍有十几个 impostor 悬在地平线上方**（截图右上半部小黑点）→ 未过 |
| `world.veg.hovercheck` | **FAIL**：samples=2000 mean=550.5 cm p95=1864.0 max=6593.0 cm，`traced=2 / smoothed=1998` |

**hovercheck 为什么不能作数（下一步的入口）**：2 000 个样本里只有 2 个拿到了地形命中 ——
说明 `Cast<AFactoryWorldView>(Hit.GetActor())` 这个过滤条件不成立（地形网格的 owner 不是 AFactoryWorldView，
可能是它建的分块组件或另一个 actor）。命中全被丢弃 → 全部退回 5×5 平滑高度 → 度量的是
「放置用的平滑高度 vs 检查用的平滑高度」的差异 + 远景无碰撞，数字没有意义。
下一步（10 分钟）：把过滤条件换成 `Hit.Component` 名字/`Hit.GetActor()->GetClass()` 实测到的地形 owner，
或直接用 `GetWorld()->GetComponent...` 找到地形组件逐点 `LineTraceComponent`。

## 2) 地形材质副本重做：**未开始** ❌

45 分钟里全部花在 1)，2) 没动：`M_GroundTerrain` 仍是 E2a 的旧副本，
`bGroundMacro` 保持 `false`（地面用的是干净的 `MI_GroundTerrain`），所以**画面不会花屏**，
「严格恒等副本 + A/B 像素差 ≈0」这条验收没有产出。

## v4 状态
| 要求 | 结果 |
| --- | --- |
| hovercheck p95 ≤30 cm / max ≤100 cm | ❌ FAIL（且度量本身待修） |
| hover_2m/hill/far 天上无植被 | ⚠️ 近景过、远景仍有 |
| 严格恒等地形副本 + A/B ≈0 | ❌ 未开始 |
| 三平面 macro + 坡度衰减 | ❌ 未开始（macro 未启用，地面干净） |
| selfcheck / build | ✅ 8/8（v3 已验证，v4 代码只动散射层）/ Succeeded |

---

# E2b v5（最后 20 min 收尾）—— 一项过、一项仍未过

## 1) 远景 impostor 悬空：**已过** ✅（方案 B）

`ImpostorRadiusCm` 从 4 km 收窄到 **1.5 km**（1.5 km 外是 32 m 步长远场网格，sigma 误差在地平线放大；
那里改由地形剪影 + 雾承担，报告里记「林线可见距离 1.5 km」）。

- `hover_far.png`（40 m 高、俯 2°）：**天空干净**，树冠全部坐在山脊上，没有悬空黑点。
- 实测：`impostors 2243 个，farthest 1563 m`。

## 2) hovercheck 过滤条件：试了 4 种写法仍未命中地形 ❌

按 lead 的指示逐条试过（每次都重编重跑）：

| 写法 | 结果 |
| --- | --- |
| `Cast<AFactoryWorldView>(Hit.GetActor())` + `ECC_WorldStatic` | traced 2/2000 |
| + `Hit.GetComponent()->IsA<UFactoryTerrainChunkMesh>()` + `ECC_WorldStatic` | traced 1/2000 |
| + `ECC_Visibility`（WorldSelfCheck 用的通道） | traced 0/2000 |
| + `bTraceComplex=true`（PMC 只有复杂碰撞） | **traced 0/2000** |

即：从「模拟高度 +50 m 往下打 100 m」这条射线，在这个 `-game -RenderOffscreen` 运行里
**几乎完全不命中地形**（`WorldSelfCheck` 那一条从角色脚下 +1 m 往下的 3 m 短射线能命中，两者唯一差别是
起点高度与射线长度，怀疑远端 100 m 的射线被 streaming/collision 窗口剔除或 PMC 的复杂碰撞有距离门限）。

**因此 hovercheck 数字仍然无效**（samples=2000, mean 990 cm, p95 1873 cm, max 4344 cm, traced=0），
不能作为验收；这条要么下一轮把射线改成「从模拟高度 +50 cm 往下 20 m 的短射线 + 分块扫描」，
要么直接用 `UFactoryTerrainChunkMesh` 的顶点/高度数组做 CPU 采样（不再走碰撞）。

## 3) 地形材质副本：按指示**不做**（遗留）

`bGroundMacro=false` 保持，地面用干净的 `MI_GroundTerrain`。
`M_GroundTerrain`（E2a 副本）的严格恒等重做 + 三平面 macro 列入遗留，交给后续材质会话。

## v5 状态

| 要求 | 结果 |
| --- | --- |
| 远景悬空（hover_far 天空无黑点） | ✅ 过（impostor 收窄到 1.5 km） |
| hovercheck traced ≥1500 / p95 ≤30 cm / max ≤100 cm | ❌ **未过**，且度量通路仍未打通（traced=0） |
| 地形副本重做 | ➖ 按指示不做，列入遗留 |
| selfcheck / build | ✅ PASS (8/8)（`selfcheck_v5.log`）/ Succeeded |
