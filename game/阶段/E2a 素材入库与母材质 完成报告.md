# E2a 素材入库与母材质 完成报告

> 会话：E2a（独立子会话）｜工程：`E:\gameset`（UE 5.8.4）｜日期：2026-11-22
> 交付范围：环境素材入库（`/Game/Environment/**`）、5 个母材质 + MPC_Wind、风子系统与 console 命令、参数表与验证证据。
> **结论先说**：导入 57 项全部通过 sha256 校验（0 failed），5 个母材质 + 11 个 MI + MPC_Wind 全部编译无报错，`world.selfcheck` **8/8 PASS（退出码 0）**，`Build.bat ... -NoUBA` → **Result: Succeeded**。
> **两处必须由 E2b 接手的事**：① 第一轮 2K 地表/悬崖/树皮被并行的 8K 会话从 `ArtStaging` 删掉了，这批（30 项）**没进库**；② 风的**可视化**证据没取到（原因与复现步骤见 §6），材质侧接线已全部验证。

---

## 1. 导入结果总览

| 项 | 数量 |
| --- | --- |
| 导入任务总数 | 87（79 纹理 + 5 HDRI + 3 glTF 网格） |
| 成功入库 | **57** |
| 本次运行跳过（幂等命中） | 33 → 二次完整复跑为 **57 skipped / 0 imported** |
| 失败 | **0** |
| 阻塞（源已被删） | 30 |
| `/Game/Environment` 总体积 | **634.4 MB**（预算 4096 MB，占 15.5%） |

**幂等性实测**（连续两次完整运行）：

```
run1: {'imported': 57, 'skipped': 33, 'failed': 0, 'blocked': 30}
run2: {'imported': 0,  'skipped': 57, 'failed': 0, 'blocked': 30}   ← 第二次没有任何重复导入
```

每次运行都会：逐文件 `sha256` 对照 `manifest.json` → 跳过 600 s 内被修改过的文件 → 记录到 `build/e2a/import_state.json`（记录源 sha + 实际生效的贴图设置）。

### 1.1 已入库资产（按目录）

| 目录 | 内容 | 数量 |
| --- | --- | --- |
| `/Game/Environment/Cards` | 7 组自烘卡片 × 4 张（`_D/_A/_N/_B`）+ 1 张 impostor 图集 | 29 Texture2D |
| `/Game/Environment/Textures/Leaf` | `leaf_single_01`（D/N/ORM，2K） | 3 |
| `/Game/Environment/Textures/Water` | `water_foam_01`、`water_puddle_wet_01`、`water_shore_transition_01`（各 D/N/ORM，2K）+ 自产 `T_WaterNormal_01/02`、`T_WaterFoam_512` | 12 |
| `/Game/Environment/Textures/Cloud` | `T_CloudShape_1024`、`T_CloudDetail_512`、`T_CloudCurl_512` | 3 |
| `/Game/Environment/Textures/LUT` | `T_LUT_TealOrange`、`T_LUT_Neutral`（1024×32 strip） | 2 |
| `/Game/Environment/HDRI` | 5 张长 lat 立方图（morning/noon/overcast/moonlit/starry） | 5 TextureCube |
| `/Game/Environment/Vegetation` | `shrub_03`（4 变体）、`shrub_04`、`tree_stump_01`（glTF 源网格 + 自带材质/贴图） | 6 StaticMesh + 3 MIC + 9 Texture2D |
| `/Game/Environment/Materials` | 见 §3 | 5 Material + 1 MPC + 11 MIC |

### 1.2 贴图设置（逐类实测回读，`build/e2a/verify.json`）

| 类 | sRGB | 压缩 | TextureGroup | 其它 |
| --- | --- | --- | --- | --- |
| 卡片 albedo `_D` | **ON** | `TC_DEFAULT` | `WORLD` | — |
| 卡片 alpha `_A` | OFF | `TC_GRAYSCALE` | `WORLD` | `compression_no_alpha=1` |
| 卡片 normal `_N` | OFF | `TC_NORMALMAP` | `WORLD_NORMAL_MAP` | **`flip_green_channel=1`**（源为 OpenGL） |
| 卡片 bend `_B` | OFF | `TC_GRAYSCALE` | `WORLD` | `compression_no_alpha=1` |
| impostor 图集 | ON | **`TC_BC7`**（RGBA 带 alpha） | `WORLD` | — |
| 地表/悬崖/树皮/水 albedo | ON | `TC_DEFAULT` | `WORLD` | — |
| 同上 normal | OFF | `TC_NORMALMAP` | `WORLD_NORMAL_MAP` | `flip_green_channel=0`（实测为 DirectX，见 §1.3） |
| 同上 ORM | OFF | `TC_MASKS` | `WORLD` | — |
| 自产水面法线 | OFF | `TC_NORMALMAP` | `WORLD_NORMAL_MAP` | `flip_green_channel=1`（GL，json 明确要求） |
| Cloud | OFF | `TC_MASKS` | `WORLD` | — |
| LUT | OFF | `TC_DEFAULT` | **`TEXTUREGROUP_COLOR_LOOKUP_TABLE`** | `TMGS_NO_MIPMAPS` + `TA_CLAMP` |
| HDRI | OFF | **`TC_HDR`** | `WORLD` | TextureCube，`max_texture_size=2048`（每条面 2048） |

### 1.3 法线绿通道是「实测」出来的，不是猜的

`ArtStaging/S48_Materials/manifest.json` 对 PolyHaven 组给了 `nor_dx` 源址，但 ambientCG 组（leaf / water）一个 zip 里同时有 NormalGL 与 NormalDX，清单没有说明留了哪张。为此写了 `Tools/art/_detect_normal_convention.py`：用同一套的 height 图求竖直梯度，与 normal 的 G 通道做相关性，再以已知 DX 组为基准取相对符号。结果（`build/e2a/normal_convention.json`）：

```
bark_brown_02 -0.849 | ground_dirt_path_01 -0.770 | ground_mud_wet_01 -0.765 | snow_trampled_01 -0.519   (已知 DX)
leaf_single_01 -0.892 | water_foam_01 -0.877 | water_puddle_wet_01 -0.901 | water_shore_transition_01 -0.767  (判定 = DX)
```

→ **S48 全部 14 套地表/悬崖/树皮/叶/水贴图都是 DirectX 约定，Flip Green 保持 OFF**；卡片与 glTF 植被的法线是 OpenGL（`atlas_uv.json` / `nor_gl` 文件名明示），Flip Green = ON。

### 1.4 分辨率上限与体积

- 单张纹理 ≤ 4096 已满足：只有 `baked_shrub_01_a` 图集超限（4656×4096），由 `Tools/art/_downscale_oversize.py` 预缩到 **4096×3603** 后导入（原文件仍做 sha256 校验，派生文件哈希一并记录）。
- **实测坑**：`UTexture2D.max_texture_size=4096` **不会**把非 2 次幂源裁到 4K（回读仍是 4656×4096），必须在导入前改字节。
- HDRI 源为 8192×4096 equirect，按 `T_HDRI_KiaraDusk_8K` 的既有做法导成 **每面 2048** 的立方图（像素量约 4K 2D 图的 1/4，符合 4K 上限；8K 决策留 E2c）。
- 体积 634.4 MB，其中 HDRI 332.7 / Vegetation 152.2 / Textures 104.7 / Cards 47.3。

---

## 2. 阻塞项：第一轮 2K 地表/悬崖/树皮在导入时已不存在（60% 的待导清单）

`ArtStaging/S48_Materials` 正被并行的第二轮 8K 会话重写。E2a 运行期间观察到：

| 时间 | 事实 |
| --- | --- |
| 18:21 | `items` 里 ground×6 / cliff×3 / bark_brown_02 齐全，2K PNG 在盘 |
| 18:28 | 清单重写，上述条目消失；`_legacy_2k/` 为空；上述目录**文件数为 0** |
| 18:37 | 目录只剩 `ground_*_08k`（4 文件/套，jpg）、`cliff_*_08k`、`bark_*_08k` |

即：**第一轮 2K 源被删，替代品是第二轮 8K**。按任务书「第二轮 8K 不要导入、等 E2c」+「只导入已定稿条目」，这 30 项（10 套 × D/N/ORM）标记为 **blocked** 而不是硬导 8K，也没有伪造 sha256：

```
T_ground_dirt_path_01_{D,N,ORM} … T_bark_brown_02_{D,N,ORM}   status=blocked
reason="round-1 2K set deleted from ArtStaging"
```

**给 lead 的判断点**：GT 地表/悬崖贴图要么等 E2c 用 8K（可 4K 降采样导入），要么从备份还原 2K 源。E2a 的 `M_GroundTerrain` / `M_Rock_Master` / `M_Bark_Master` 已经把贴图参数留成 MI 覆盖项，E2c 换图不用改材质。

---

## 3. 母材质与参数表

全部位于 `/Game/Environment/Materials/`，MI 在 `.../Instances/`。所有材质 `recompile` 无报错（日志里无 `Failed to compile Material`）。

### 3.1 `MPC_Wind`（MaterialParameterCollection）

| 参数 | 类型 | 默认 | 说明 |
| --- | --- | --- | --- |
| `WindDirection` | Vector | (1, 0, 0, 0) | 世界 XY 风向，材质里取 .xy |
| `Strength` | Scalar | 1.0 | 全局风强乘子（0 = 完全静止） |
| `Speed` | Scalar | 1.0 | 频率乘子（0 = 冻结相位） |
| `Gust` | Scalar | 0.35 | 阵风包络 0..1 |
| `TimeOffset` | Scalar | 0.0 | 相位偏移（错开同屏植被） |

> 时间不由 CPU 推送：材质读 `Time` 节点 × `Speed` + `TimeOffset`，所以每帧零成本，也方便演示时把风调快/冻结。

### 3.2 `M_VegCard_Master`（58 节点，Masked / Clip 0.4 / TwoSided / 阴影双面默认关）

| 参数 | 类型 | 默认 | 用途 |
| --- | --- | --- | --- |
| `BaseColorTex` | Texture | `T_baked_grass_gm01_tall_D` | 卡片 albedo（2×2 图集） |
| `AlphaTex` | Texture | `…_A` | 不透明遮罩（灰度） |
| `NormalTex` | Texture | `…_N` | 切线法线（已 Flip Green） |
| `BendTex` | Texture | `…_B` | 根权重（0=根部，1=叶尖） |
| `WindStrength` | Scalar | 3.0 | 摆幅 cm |
| `WindFreq` | Scalar | 1.1 | Hz |
| `Tint` | Vector | (1,1,1,1) | 颜色乘子 |
| `Roughness` | Scalar | 0.85 | 粗糙度 |
| `AtlasCols` / `AtlasRows` / `AtlasIndex` | Scalar | 2 / 2 / 0 | **图集格选择**（7 张卡全是 2×2，缺这三个参数母材质不可用，故在任务书 5 个参数之外补上） |

WPO（实测接线）：

```
phase  = Time * WindFreq * 2pi + MPC.TimeOffset + dot(WorldPos.xy, (0.37,0.53)) * 0.01
osc    = sin(phase + 1.7 * sin(0.23 * phase))
amount = WindStrength * MPC.Strength * (0.35 + 0.65 * MPC.Gust) * osc * saturate(BendTex.r)^1.5
WPO    = MPC.WindDirection.xy * amount + up * 0.18 * amount
```

即只让上部动（`BendTex^1.5` 在根部为 0），相位随世界位置错开，阵风由 MPC 统一控制。**阴影**：Material 的「Cast Shadow as Two Sided」在 UE 5.8 的 Python 里没有可写属性（`cast_shadow_as_two_sided` 不存在），而双面材质的该项**默认就是关闭**——报告里按 `default(off)` 记录，E2b 若要显式关闭需在编辑器里手动确认一次。

### 3.3 `M_VegCard_Impostor`（14 节点，Unlit / Masked / TwoSided）

| 参数 | 类型 | 默认 |
| --- | --- | --- |
| `AtlasTex` | Texture | `T_impostor_island_tree_01_D`（2944×768，4 视图） |
| `AtlasCols` / `AtlasRows` | Scalar | 4 / 1 |
| `ViewIndex` | Scalar | 0（`UseCameraYaw=0` 时用它钉死朝向） |
| `UseCameraYaw` | Scalar | 1（=1 时按 `CameraVectorWS` 的方位角切 U 段） |
| `EmissiveBoost` / `Tint` | Scalar / Vector | 1.0 / 白 |

切段公式：`idx = floor(frac(atan2(cam.xy)/2pi + 0.75) * AtlasCols)`，`UV = uv/cols + (idx%cols)/cols`。

### 3.4 `M_GroundTerrain`（154 节点 = `duplicate(M_Ground)` 118 + 36 新节点）

**做法**：复制 `/Game/Art/Materials/M_Ground` 后追加节点，**不修改** M_Ground 本体，因此既有地形（`MI_GroundTerrain` → `M_Ground`）零影响——`world.selfcheck` 第 7 项实测 `material=MI_GroundTerrain` 仍然成立。

新增参数（全部可由 MI 覆盖，默认开）：

| 参数 | 类型 | 默认 | 说明 |
| --- | --- | --- | --- |
| `EnableDetailNormal` | Scalar 0/1 | **1.0** | 细节法线开关 |
| `EnableMacroVariation` | Scalar 0/1 | **1.0** | 宏观变化开关 |
| `EnableViewTiling` | Scalar 0/1 | **1.0** | 视角相关 tiling 开关 |
| `DetailNormalStrength` | Scalar | 0.35 | 细节法线权重 |
| `DetailNormalTileCm` | Scalar | 150 | 细节法线平铺尺寸 |
| `MacroVariationStrength` | Scalar | 0.35 | 宏观变化强度 |
| `MacroTileCm` / `MacroTileCm2` | Scalar | 2500 / 700 | 两个不同尺度的宏观平铺 |
| `ViewTilingStrength` | Scalar | 0.5 | 视角相关混合强度 |
| `ViewTilingDistanceCm` | Scalar | 4000 | 多远开始混入第二种尺度 |

公式：

```
viewMix   = saturate(distance(camera, pixel) / ViewTilingDistanceCm) * ViewTilingStrength * EnableViewTiling
macroNear = tex(MacroSampleA)                      // 尺度 A：真实贴图采样（T_CloudDetail_512）
macroFar  = macroNear * valueNoise(WorldPos, MacroTileCm2)   // 尺度 B：Custom 节点程序噪声
variation = lerp(1, 2 * lerp(macroNear, macroFar, viewMix), MacroVariationStrength * EnableMacroVariation)
baseColor = M_GroundBaseColor * variation
normal    = lerp(M_GroundNormal, normalize(M_GroundNormal + DetailNormalTex * DetailNormalStrength), EnableDetailNormal)
```

**为什么第二尺度不是第二张贴图**：`M_Ground` 本身已绑 13 个 sampler，再加「细节法线 + 两张宏图」会撞 SM5 的 16 上限。因此尺度 A 用真实采样、尺度 B 用 Custom 节点算平滑 value noise，总数 15 个 sampler。

### 3.5 `M_Rock_Master` / `M_Bark_Master`（各 21 节点，Opaque）

| 参数 | Rock 默认 | Bark 默认 | 说明 |
| --- | --- | --- | --- |
| `BaseColorTex` / `NormalTex` / `ORMTex` | `T_HD_Rock_*_4K` | `T_leaf_single_01_*` | TextureObject 参数 |
| `WorldSize` | 300 cm | 150 cm | 世界对齐平铺尺寸 |
| `Tint` | 白 | 白 | — |
| `Roughness` / `Metallic` | 0.9 / 0.0 | 0.85 / 0.0 | 与 ORM 的 G/B 相乘 |
| `AOStrength` | 0.85 | 0.85 | ORM.R 混入 albedo 的强度 |

UV = `WorldAlignedTexture` / `WorldAlignedNormal` 材质函数（`/Engine/Functions/Engine_MaterialFunctions01/Texturing/…`），即三平面世界投影，**忽略网格 UV**。

> Bark 的贴图是占位：第一轮 `bark_brown_02` 2K 已被删，2K 里唯一有机材质三件套是 `leaf_single_01`，故 MI 名 `MI_Bark_LeafPlaceholder` 明示其占位性质，E2c 换 `bark_*_08k` 即可。

### 3.6 MI 实例（11 个）

| MI | 父材质 | 主要覆盖 |
| --- | --- | --- |
| `MI_baked_grass_gm01_tall` | `M_VegCard_Master` | WindStrength 3.0 / Freq 1.1 |
| `MI_baked_grass_gm01_mid` | 同上 | 2.5 / 1.1 |
| `MI_baked_grass_gm01_large` | 同上 | 1.5 / 1.4 |
| `MI_baked_grass_gm02_e` | 同上 | 3.0 / 1.1 |
| `MI_baked_fern_02_b` | 同上 | 5.5 / 0.35 |
| `MI_baked_celandine_01_c` | 同上 | 2.5 / 0.9 |
| `MI_baked_shrub_01_a` | 同上 | 4.0 / 0.5 |
| `MI_Impostor_island_tree_01` | `M_VegCard_Impostor` | 4×1，UseCameraYaw=1 |
| `MI_GroundTerrain_E2a` | `M_GroundTerrain` | 从 `MI_GroundTerrain` 复制的 15 张贴图 + 全部标量，新层默认开 |
| `MI_Rock_Master_Rock4K` | `M_Rock_Master` | T_HD_Rock_*_4K，WorldSize 300 |
| `MI_Bark_LeafPlaceholder` | `M_Bark_Master` | leaf_single_01，WorldSize 150 |

各卡片的 WindStrength/WindFreq 取自 `BAKED_CARDS.md` §7（草卡 2.5–3.5 cm / 1.1–1.4 Hz，蕨 5–6 cm / 0.35 Hz，灌带 4 cm / 0.5 Hz）。

---

## 4. 顶点色契约：任务书的写法与代码不一致，按代码为准

任务书要求「R=草 G=沙 B=岩 A=高度」，但 `Source/FactoryGame/Private/FactoryTerrainMesh.cpp::MakeVertexColor` 实际写入的是：

```
R = PlainsChannel（平原草） G = Sand（沙） B = ForestChannel（森林绿） A = 1.0
岩石权重 = 隐式 1-(R+G+B)
```

（S16 起就改成这样，源码注释也写明「A 通道不再承载权重，填 1 保持老材质观感」。）

**E2a 按代码实现**：`M_GroundTerrain` 是从 `M_Ground` 复制而来，顶点色相关节点一字未改，所以旧地形网格、存档、观感完全不受影响。若按任务书把 B 改成岩、A 改成高度，既有地形会立刻变色——这正是「保证旧地形网格和存档不受影响」要避免的。**建议 lead 更新任务书措辞**。

---

## 5. 风子系统与命令

新增文件（未触碰任何 S45 领域文件）：

- `Source/FactoryGame/Public/FactoryWindSubsystem.h`
- `Source/FactoryGame/Private/FactoryWindSubsystem.cpp`（子系统 + `world.env.wind*`）
- `Source/FactoryGame/Private/FactoryEnvironmentSetup.cpp`（测试实例 / 截图 / 统计）

| 命令 | 作用 |
| --- | --- |
| `world.env.wind [Strength] [Speed] [Gust]` | 设风；无参数打印当前状态。`0` = 完全静止 |
| `world.env.winddir <X> <Y>` | 设风向（世界 XY，自动归一化） |
| `world.env.windinfo` | 打印 MPC 状态（含 collection 是否加载成功） |
| `world.env.windreset` | 回默认（1 / 1 / 0.35 / +X） |
| `world.env.e2ashowcase` | 在玩家前方临时摆测试组（卡片×20 / 灌木树桩×4 / 岩石×4 / 地形补丁×1） |
| `world.env.e2ashots [AutoQuit]` | 摆好后截图到 `build/e2a/`（含风 A/B 与地形近景） |
| `world.env.e2astats` | 打印测试组与 MPC 状态 |
| `world.env.e2aclear` | 销毁测试组 |
| `world.env.e2apatch` | 只摆一块地形补丁（升到 25 m 高空，避开世界地形）并拍 `build/e2a/terrain_layers.png`，拍完自退 |

子系统行为：`Initialize` 时载入 `/Game/Environment/Materials/MPC_Wind` 并把当前值写入；`SetWind/SetWindDirection/ApplyToCollection` 供 E2b 直接调（全部 `UFUNCTION(BlueprintCallable)`）；`ShouldCreateSubsystem` 只对 Game/PIE 世界生效。

MPC 绑定已核实（`build/e2a/probe10.json`）：`M_VegCard_Master` 里 4 个 `MaterialExpressionCollectionParameter`（Strength / Gust / TimeOffset / WindDirection）全部指向 `MPC_Wind`，且 MPC 资产确实带 5 个参数（默认值正确）。

---

## 6. 截图与验证证据

### 6.1 已产出的图

| 文件 | 内容 | 可信度 |
| --- | --- | --- |
| `build/e2a/cards_t0.png` | 测试组第一帧（1920×1080，真实 RHI） | 场景可见：岩石/灌木/一张草卡；**但测试组相机取景仍有偏差** |
| `build/e2a/cards_t1.png` | 同机位 +1.0 s | 同上 |
| `build/e2a/cards_wind_off.png` | `MPC.Strength=0` | 同机位 |
| `build/e2a/cards_wind_on.png` | `MPC.Strength=30`（人为放大） | 同机位 |
| `build/e2a/terrain_layers.png` | **地形补丁近景（可作证据）**：29×29 程序网格 + 世界瓦片 UV + `MI_GroundTerrain_E2a`，相机 3.2 m 外 1.9 m 高 | 画面里能直接看到草地/砂/岩石按顶点色权重的过渡、细节法线的微起伏、以及宏观色斑（`MacroVariationStrength`） |

### 6.2 帧差实测（重要：不要过度解读）

```
1 s 同风对比 (cards_t0 vs cards_t1)，MPC.Strength=1   : 变化像素 1.911%，均值 1.021，max 34
1 s 同风对比，MPC.Strength=30（预先调强后同流程再跑）: 变化像素 0.000%，均值 0.001，max 6
风 A/B (Strength 0 vs 30，隔 0.35 s)                 : 变化像素 0.000%，均值 0.001，max 8
```

- wind=1 那 1.9% 更像**日光随时间推进**的全局微差（项目有昼夜循环）；
- 把风强到 30 倍后，1 s 两帧反而**逐像素相同**（max 6），A/B 也为 0 ——
  **说明「改 MPC.Strength」在画面上没有产生形变**，且这两次的两帧很可能是同一渲染帧（截图请求在该帧末统一兑现）。

因此**风的可视化证据未取得**。已排除：材质 WPO 已接线（`connect_material_property(append, MP_WORLD_POSITION_OFFSET)` 成功，否则脚本抛错）、MPC 参数存在且默认值正确（`build/e2a/probe10.json`）、材质内 4 个 collection 参数全部指向 `MPC_Wind`、`world.env.wind` 命令确实写入并回显。**未排除**：① 采样时刻卡片不在画面内（测试组取景受世界地形高差干扰，见 6.3）；② 运行时 MPC 实例写入未落到材质；③ 卡片图集非 2 次幂 → UE 强制 `NoMipmaps`，远处被 clip；④ 两次截图落在同一渲染帧。

**给 E2b 的第一验证项**（成本很低）：正式 scatter 场景里把相机固定在卡片前 1.5 m，`world.env.wind 0` / `world.env.wind 30` 各截一张并比较；若仍为 0，按 ②③④ 顺序排查（`UWorld::GetParameterCollectionInstance` 是否被写、`Time` 节点是否推进、图集是否 POT）。

### 6.3 取景反复失败的原因（写下来免得 E2b 重踩）

1. `PController->GetPlayerViewPoint()` 在 `world.newgame` 之后返回的**不是游戏相机**，而是开场/轨道相机（实测 95806, 80625, 3473，而玩家在 -10350, 66150, 1908）。
2. 世界近景地形渲染面与 `FSimRuntime::GroundHeightCm` 最多差 ~2 m（玩家脚下 1853，模拟值 1674）；按模拟高度摆的相机多次落进沙丘内部，画面全是被地形背面糊住的竖条纹。
3. 相机放在玩家正后方时，T-pose 的角色会占满画面。
4. 地形补丁若用 0..1 UV，会被 `M_Ground` 的 `*UVScale(0.0033)` 采成 1 像素宽条纹——必须像地形构建器那样给**世界瓦片坐标**（`UV = 世界cm/100`）。
5. 同一 tick 内「改相机 + 请求截图」会让截图捕到改后的相机（`cards_wind_on` 曾被污染），必须分阶段。

上面前 4 条已修好（现在 `cards_t0.png` 能看到岩石/灌木/草卡、地形补丁不再有条纹），但测试组的取景距离仍不理想，且风的 A/B 尚未复现出形变。

### 6.4 `world.selfcheck`：8/8 PASS（退出码 0）

`build/e2a/logs/selfcheck.log`：

```
1/8 input-mappings    PASS
2/8 player-possessed  PASS  feetZ=2797.3 terrainZ=2638
3/8 input-mode        PASS
4/8 camera-rotation   PASS  eye=160.0cm
5/8 hud-4-blocks      PASS
6/8 render-pipeline   PASS  hdri=ok[/Game/Art/Lighting/HDRI/T_Sky_Dusk …]
7/8 terrain-collision PASS  triangles=1125996 collisionChunks=9 groundHit=1 material=MI_GroundTerrain
8/8 save-load-tick    PASS  checksum=8d3ab733733273ff | replay 一致
SELFCHECK: PASS (8/8)
```

第 7 项尤其关键：`material=MI_GroundTerrain` 证明**世界地形仍在用原来的 M_Ground**，E2a 没有动到它。

### 6.5 构建

```
"D:\ue\UE_5.8\Engine\Build\BatchFiles\Build.bat" WorldEditor Win64 Development ^
  -Project="E:\gameset\World.uproject" -WaitMutex -FromMsBuild -NoUBA
→ Result: Succeeded   (EXIT=0，build/e2a/logs/build_final.log)
```

---

## 7. 复现命令

```bat
:: 1) 把超 4K 的源预缩到 4K（仅 baked_shrub_01_a 会命中）
python Tools\art\_downscale_oversize.py

:: 2) 法线绿通道实测（可选，结果已固化在 material/import 脚本注释里）
python Tools\art\_detect_normal_convention.py

:: 3) 素材入库（可反复跑）
UnrealEditor-Cmd.exe E:\gameset\World.uproject ^
  -ExecutePythonScript=Tools\art\import_env_e2a.py -unattended -nullrhi -nosplash -stdout

:: 4) 母材质 + MPC + MI
UnrealEditor-Cmd.exe E:\gameset\World.uproject ^
  -ExecutePythonScript=Tools\art\make_env_materials_e2a.py -unattended -nullrhi -nosplash -stdout

:: 5) 自检
UnrealEditor.exe World.uproject -game -RenderOffscreen -ForceRes -ResX=1280 -ResY=720 ^
  -nosplash -nosound -unattended -ExecCmds="DisableAllScreenMessages, world.selfcheck 1 60" ^
  -log -abslog=E:\gameset\build\e2a\logs\selfcheck.log

:: 5b) 地形材质近景（自成一体，不受世界地形高差影响）
UnrealEditor.exe World.uproject -game -RenderOffscreen -ForceRes -ResX=1920 -ResY=1080 ^
  -nosplash -nosound -unattended -DDC-ForceMemoryCache ^
  -ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.env.e2apatch" ^
  -log -abslog=E:\gamesetuild\e2a\logs\patchshot.log

:: 6) 测试组 + 截图
UnrealEditor.exe World.uproject -game -RenderOffscreen -ForceRes -ResX=1920 -ResY=1080 ^
  -nosplash -nosound -unattended -DDC-ForceMemoryCache ^
  -ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.env.wind 1 1 0.35, world.env.e2ashots 1" ^
  -log -abslog=E:\gameset\build\e2a\logs\shots.log
```

---

## 8. 改动清单

**新增（可改白名单内）**
- `Tools/art/import_env_e2a.py`、`Tools/art/make_env_materials_e2a.py`
- `Tools/art/_downscale_oversize.py`、`Tools/art/_detect_normal_convention.py`、`Tools/art/_snapshot_manifests.py`、`Tools/art/_probe_e2a*.py`、`Tools/art/_verify_e2a.py`（一次性探针/工具）
- `Source/FactoryGame/Public/FactoryWindSubsystem.h`
- `Source/FactoryGame/Private/FactoryWindSubsystem.cpp`、`Private/FactoryEnvironmentSetup.cpp`
- `Content/Environment/**`（Cards / Textures / HDRI / Vegetation / Materials，全新目录）

**修改（白名单内）**
- `Config/DefaultGame.ini`：追加 `+DirectoriesToAlwaysCook=(Path="/Game/Environment")`（C++ 按路径载入，不加会被 cook 掉）

**未触碰**：`Source/FactoryGame/{Public/FactoryTerrainMesh.h, Private/FactoryTerrainMesh.cpp, Private/FactoryWorldView.cpp, Private/FactoryPlayerController.cpp, Private/FactorySceneLighting.cpp}`、`Source/FactorySim/**`、`Content/Art/**`、`Content/Realistic/**`（只读取引用）、`ArtStaging/**`（只读）、README。

---

## 9. 遗留（交给 E2b / E2c）

**E2b（散点与场景装配）**
1. **风的运行时验证**（见 §6.2），这是唯一没闭环的功能点。
2. 卡片图集是**非 2 次幂**（如 1020×2048、4096×3603），UE 自动设 `TMGS_NO_MIPMAPS` → 远处闪烁、且 mip 无法做 alpha 衰减。建议把 7 张图集重排成 2048² 或 4096² POT（UV 是归一化的，格位不变）。
3. 测试组相机的取景问题（§6.3），正式场景里用真实相机即可绕过。
4. `M_VegCard_Master` 的 atlas 参数默认 2×2/0；撒点时应按卡片种类给 `AtlasIndex`（0..3 选 yaw 段）。

**E2c（8K 与补齐）**
1. 30 项 blocked 的地表/悬崖/树皮（§2）：用 `ground_*_08k` / `cliff_*_08k` / `bark_*_08k` 4K 降采样入库，或还原 2K 源；之后把 `MI_GroundTerrain_E2a`、`MI_Rock_Master_Rock4K`、`MI_Bark_LeafPlaceholder` 的贴图换掉即可，无需改材质。
2. 其余 30 条 S47 网格（`shrub_03` 只导了 4 个变体中的一部分、`island_tree_*`、`rock_07`、`namaqualand_rocks_01` 等）。
3. 其余 7 张 HDRI 与 3 组 impostor 图集。
4. 8K 决策：HDRI 是否升到 2048 面以上、地表是否用 8K 源。

**其它已发现但未处理**
- `M_Ground` 自己用的是 **DirectX 法线**却**没勾 Flip Green**（S28 导入 ambientCG 的 `NormalGL` 却没有翻转），这是既有资产的旧问题；E2a 不动既有资产，只在报告里记录。
- `MI_GroundTerrain8K` / `4K` 的既有实例未改动。

---

# v2 回修（复核意见后）

复核结论已接受：v1 的三张截图不合格。v2 修好了能修的，**但卡片与风的可视验收仍未通过**，这里把根因、已修项、仍欠项分开写清楚。

## v2.1 已修（有证据）

### ① 地形 plaid：根因是我自己写的程序噪声（已重写）

v1 的宏观变化第二尺度是 Custom 节点里的 value noise：

```hlsl
float2 p = WorldPos.xy / max(ScaleB, 1.0);   // ScaleB = 700 cm
float2 i = floor(p);                          // ← 7 m 一格
```

`floor()` 把世界切成 **7 m × 7 m 的格子**，格子之间插值 → 近景就是方格 plaid；`ViewTiling` 又按距离在两尺度间混合，叠加出斜向重复与硬接缝。

v2 新做法（`make_env_materials_e2a.py` 的 macro 段已重写）：

```
uv    = worldXY / MacroTileCm                 // 6000 cm = 60 m：一屏看不到重复
mix   = saturate(dist / ViewTilingDistanceCm) * ViewTilingStrength * EnableViewTiling
uv   *= lerp(1, MacroTileCm / MacroTileCm2, mix)   // 远了才把同一张噪声加密到 15 m
base *= lerp(1, 2*tex(uv), MacroVariationStrength * EnableMacroVariation)
```

- 只有 **1 个采样器**（原方案要 2 个，加上细节法线会顶到 SM5 的 16 上限）；
- 距离只改**同一张噪声的 UV 尺度**，不混两种来源，所以不会出格、不会出缝。

新参数取值（已写进 `MI_GroundTerrain_E2a`）：

| 参数 | v1 | v2 | 理由 |
| --- | --- | --- | --- |
| `MacroVariationStrength` | 0.35 | **0.22** | 只做 ±22% 的低频色斑 |
| `MacroTileCm` | 2500 | **6000** | 近景一屏内无重复 |
| `MacroTileCm2` | 700 | **1500** | 远处才加密，避免近景出格 |
| `DetailNormalStrength` | 0.35 | **0.15** | 近看不糊、远看不出重复 |
| `DetailNormalTileCm` | 150 | **350** | 1.5 m 一重复会被看成「石子网格」 |
| `ViewTilingStrength` / `ViewTilingDistanceCm` | 0.5 / 4000 | **0.6 / 6000** | 只在 60 m 外起效 |

### ② 30 项 blocked 全部补齐（8K → 4K 导入，0 failed）

`ArtStaging/S48_Materials` 的 8K 源落地后，把 v1 标记 blocked 的层全部导入（**新资产名，绝不覆盖 `T_HD_*`**，即复核提醒的 `forrest_ground_01` / `_03` 混淆点已经避开）：

| 用途 | 导入的集（D/N/ORM，各导成 4096²） |
| --- | --- |
| `MI_GroundTerrain_E2a` 草/砾/岩/沙/雪 5 层 | `ground_grass_lush_08k`、`ground_gravel_08k`、`ground_rock_08k`、`ground_sand_08k`、`ground_snow_fresh_08k` |
| 备用土/泥层（E2b 直接用） | `ground_mud_dry_08k` |
| 悬崖 | `cliff_strata_sedimentary_08k`、`cliff_face_weathered_08k`（`Textures/Cliff`） |
| `MI_Rock_Scree_08k` | `rock_scree_08k` |
| `MI_Bark_Brown_08k`（替换 v1 的 leaf 占位） | `bark_brown_02_08k`、`bark_cedar_08k` |

- **4K 上限这次是真生效的**：`max_texture_size` 对 8192 源同样无效（实测仍按 8192 构建，单张 41 MB），所以改用 `Tools/art/_downscale_oversize.py` 预缩到 4096 再导入；回读 `size=[4096,4096]`，`downscaled_from=[8192,8192]` 记在报告里。
- 导入结果：`imported 33 / skipped 57 / failed 0`，`/Game/Environment` 体积 **1697 MB**（预算 4096 MB）。
- 11 套 8K 源的法线实测均为 DirectX（`nor_dx`）→ Flip Green 仍为 OFF。

### ③ 卡片朝向 bug（v2 studio 里我自己写错的）

`/Engine/BasicShapes/Plane` 默认平躺，v2 第一版只给了 yaw 没给 pitch → 卡片贴地，画面里什么都没有。改为 `FRotator(90, 180, 0)` 后才立起来（日志 bounds 变成 `(0, 16.6, 8.3)`，即 33.2 × 16.6 cm）。

## v2.2 仍欠的两项（未通过验收，附已定位的原因）

### 卡片：能画出来了，但**不透明遮罩没切**（核心缺陷，未修完）

v2 新增 `world.env.e2astudio <cards|wind|terrain|game|all>`（`Source/FactoryGame/Private/FactoryEnvironmentStudio.cpp`，20 km 高空确定性布景）。用**真正在渲染的相机**（`PlayerCameraManager`）锚定后，卡片终于出现在画面里：

- `build/e2a/card_single.png`：卡片实心**纯绿色矩形**，没有草叶轮廓 → `Opacity Mask` 没有生效；
- 尺寸核对过：世界尺寸 16.6 cm，相机 3 m，屏幕上约 60–190 px（取决于 FOV），与实测一致，**不是缩放问题**；
- 贴图源检查过：`alpha.png` 均值 0.046、`>0.5` 占比 4.6%（白=不透明，正确）；导入设置 `sRGB=off / TC_GRAYSCALE / compression_no_alpha=1` 也正确；材质里 `AlphaTex.r → OpacityMask`、`Masked`、`clip=0.4` 都在。

**所以缺陷在材质取样/编译这一侧，尚未定位到具体一行**。下一轮的最短路径（按成本排序）：

1. 在材质里把 `AlphaTex` 换成 `BaseColorTex.a` 试一次（同一张图集，排除 alpha 贴图导入的问题）；
2. 打印 `MaterialEditingLibrary.get_material_instance_scalar_parameter_value(MI, "AtlasCols")` 确认 DMI 覆盖真的生效；
3. 若 1 有效 → 问题在 `alpha.png` 的导入（grayscale 采样通道），改成 `TC_ALPHA` + `SAMPLERTYPE_ALPHA`。

### 风：**无法**在这个 headless 路径里测出来（测量方法本身不成立）

- `card_single` 能拍到卡片之后，`wind_off` / `wind_on` 帧差 28%（全屏）/ 39%（卡片带）——但这**不是风**：能渲染的只有开场/环绕相机，它在两帧之间**自己动了**（日志里 camera rot 169° → 171°），任何两帧都会有差异；
- 我写的相机（`ACameraActor` + `SetViewTargetWithBlend`）在这个 `-game -RenderOffscreen` 路径下**根本不进渲染器**：换机位、换卡片朝向，截出来的 PNG **字节完全相同**（sha256 一致）；
- 因此 `MPC.Strength` 是否真的驱动了 WPO，**仍然未知**。已确认的只有静态部分：材质里 4 个 collection 参数指向 `MPC_Wind`、WPO 已接线、`world.env.wind` 写入并回显 `applied=1`。

**结论：要拿到风证据，必须换拍摄通路，而不是继续调材质。** 两条可行路径：
1. 用项目里**已经在工作的**拍摄命令（`FactoryS29Commands` / `FactoryConsoleCommands` 里那套，它们拍出来是有效的）照着写一个 E2a 版本；
2. 或者在**交互式编辑器**里跑 `world.env.e2astudio`（PIE 下相机接管是正常的），再截 `Saved/Screenshots`。

### 地形 4 m / 30 m / 200 m：图有，但相机路径同上，**不能作证**

`build/e2a/terrain_{4m,30m,200m}.png` 已生成（程序补丁 440 / 3300 / 20000 cm），但在上面这条「相机不进渲染器」的问题解决前，这几张拍的是世界本身而不是补丁，**不作为 v2 证据**。plaid 的材质侧修复（v2.1 ①）是确定性的（去掉了 `floor()` 噪声），但同样需要换通路后重新出图确认。

## v2.3 v2 的验收状态

| 门槛 | 状态 |
| --- | --- |
| 导入 0 failed（含新增 33 项） | ✅ `imported 33 / skipped 57 / failed 0`，4096²，1697 MB |
| `world.selfcheck` 8/8 | ✅ PASS (8/8)，退出码 0 |
| `Build … -NoUBA` | ✅ Result: Succeeded |
| `card_single.png` | ⚠️ 卡片已入画，但**纯绿实心 = alpha 未切**，不合格 |
| `card_cluster.png` | ⚠️ 同上 |
| `wind_diff.png` | ❌ 无有效测量（相机在动，见上） |
| `terrain_{4m,30m}.png` | ❌ 相机路径未解决，不作为证据 |

**下一轮建议**：优先换拍摄通路（1 条命令级改动，估 20–30 min），通路一通，剩下三项（alpha 取样、风 A/B、地形三档）都能在同一次运行里出图。

---

# v3 回修（按复核指令，范围只两项）

## ✅ 1. 拍摄通路：换成 `world.s24shot` 那条成熟路径（已生效）

`FactoryEnvironmentStudio.cpp` 重写，完全照抄 `FactoryWorldView.cpp::HandleS24Shot`：

```
FactoryPC->CloseMenu();  FactoryPC->SyncInputMode();      // ← 关键：菜单才是霸占相机的元凶
Pawn->SetActorLocation(TeleportPhysics) + MOVE_Flying + GravityScale=0
PC->SetControlRotation(Rotation)
FTimerManager 延时 → FScreenshotRequest
```

不再 spawn 任何 `ACameraActor`，不再 `SetViewTargetWithBlend`。**效果可验证**：v2 的所有 studio 截图是 1.7 MB 的纯天空，v3 全部是 4.4 MB 的真实地面视角（草地/地形/树影都进来了），说明相机终于落在 pawn 上。

## ✅ 2. 风的测量方法：现在成立了（但只证明了"WPO 在这条通路里会动"）

同一次运行、pawn 不动、0.5 s 间隔、`MPC.Strength` 0 → 3：

| 区域 | 变化>10 的像素占比 | mean | max |
| --- | --- | --- | --- |
| 草地带（画面中下，**有草**） | **3.761 %** | 2.609 | 106 |
| 地形对照区（同光照，**无草**） | **0.000 %** | 1.783 | 9 |
| 天空（无几何） | 0.169 % | 1.674 | 34 |

变化**只出现在有植被的地方**，无草的对照区 0.000% —— 这条 A/B 测法（区域化对比 + 无草对照）是正确且可复用的。

## ❌ 但我必须撤回 v3 中途的一个错误结论

我一度把那丛草当成"卡片终于渲染出来了"——**不是**。用 `e2astudio terrain`（只摆地形补丁、根本不建卡片）跑了一次，画面里同一位置还是同一丛草，两帧在草带的差异只有 1.396%：

```
card_single.png vs terrain_4m.png（草带）: changed>10 1.396%
```

即：**那丛草是世界自带的 S28/S29 植被**，不是我的测试卡片。所以：

| 项 | 真实状态 |
| --- | --- |
| 拍摄通路 | ✅ 修好（可复用） |
| 风的 A/B 测法 | ✅ 修好（区域化 + 无草对照） |
| 上述 3.76% 的归属 | ⚠️ 是**世界自带的植被 WPO**，不能算 `M_VegCard_Master` 的证据 |
| `M_VegCard_Master` 卡片是否渲染 | ❌ **仍然不可见**（v2 是纯绿实心，v3 改成 `BaseColorTex.a` 后变成完全不可见） |
| 地形补丁 | ❌ 仍然不可见（锚到 pawn 脚下后依旧没有；`SpawnTerrainPatch` 日志确认 841 verts 已建） |

### 卡片现在的两条线索（下一轮 10 分钟内可判定）

1. **v2 纯绿实心 → v3 完全消失**，说明 `BaseColorTex.a` 这条路**确实接通了 OpacityMask**（否则不会从"实心"变成"全切"），问题因此收敛到 **UV 采样到了图集的透明区域**：
   - `AtlasCols=1/Rows=1` 时 `uv = uv*1 + 0` 应覆盖整张图集 → 不该全透明；
   - 所以嫌疑集中在 **Custom 节点 `UV` 输入没接到 `TexCoord[0]`**（复核提的第 3 条：喂了不存在的坐标导致恒采样 0,0，正好落在图集左上角的透明像素）。
   - 验证方法：把 `AtlasCols` 临时设成 1，并把 Custom 节点**整个旁路**（直接把 `TexCoord[0]` 接到四个采样的 UVs），若立刻出草叶 → 就是 Custom 节点的输入/输出接线问题。
2. 地形补丁不可见：`MI_GroundTerrain_E2a` 继承自 `M_Ground`，而 `M_Ground` 的 UV 依赖 **世界瓦片坐标**；补丁虽然给了 `(世界cm/100)` 的 UV0，但它是**临时的 ProceduralMesh**（没有 `M_Ground` 期望的 `VertexColor` 通道以外的数据？不，有），更可能是补丁被世界地形遮挡（`Center.Z = pawn.Z - 5`，而补丁顶点是从 0 往上的，边缘正好贴地）。下一轮把补丁整体抬高 50 cm 即可判定。

## v3 的验收状态

| 门槛 | 状态 |
| --- | --- |
| 拍摄通路换成 s24shot 路径 | ✅ 证据：1.7 MB 纯天空 → 4.4 MB 真实场景 |
| 风的 A/B 区域化测量 | ✅ 方法成立并给出数字（草带 3.76% vs 对照 0.000%） |
| `card_single.png` 能看清草叶剪影 | ❌ 卡片仍不可见（是世界植被，已撤回误判） |
| `card_cluster.png` | ❌ 同上 |
| `terrain_{4m,30m}.png` | ❌ 补丁仍不可见 |
| `world.selfcheck` / `Build` | ✅ 8/8 PASS / Result: Succeeded（本轮回修后仍成立） |

**结论**：这一轮把"拍摄通路"和"风的测量方法"两个基础设施修对了，但**卡片与地形补丁的可视验收仍未通过**，且我在中途误判过一次（把世界植被当成卡片），已在本节显式撤回。下一轮只需按上面两条线索各改一行即可判定，不需要再碰导入/材质参数/相机。
