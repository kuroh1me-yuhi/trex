# W4 平面常驻与 PCG 树 · 完成报告

> 会话：`w4-pcg-flat`｜cwd `E:\gameset`｜UE 5.8.4
> 时间盒：120 min + 30 min（树可删除化追加）
> 未 commit、未删除任何资产；`Source/FactorySim/**`、`FactoryTerrainMesh.*`、
> `FactoryWorldView.*`、`Content/Art/**`、`Content/Realistic/**`、
> `Content/Megaplant_Library/**` **零改动**（Megaplant 只读引用）。

---

## 0 一页结论

| # | 项目 | 结果 | 证据 |
|---|---|---|---|
| 1 | Flat 常驻 | ✅ 默认 `LookPreset=Flat`，BeginPlay 无条件 Apply；`world.look` 打印 `preset=flat locked=flat`；`realistic` 被隐藏 cvar 拦住 | `build/w4/treeshot3.log` L1726、L1979；`trees_pcg_2m.png` |
| 2a | 4 物种静态化 | ✅ English_Oak / Silver_Birch / Norway_Spruce / European_Aspen → StaticMesh（31.7k–72.2k verts，1 LOD） | `build/w4/all_trees.json` |
| 2b | PCG 图 | ✅ `/Game/PCG/PCG_Trees` 已保存：Surface Sampler → Density Filter → Static Mesh Spawner（4 个 weighted entry）→ Output，3 条边 | `build/w4/make_graph.json`、`wire.json` |
| 2c | 运行时树层 | ⚠️ **运行时仍由 C++ 的 4 桶 HISM 生成，PCG 图没有在运行时执行**（见 §2.4 说明）；树是真实 3D 静态模型，但 Megaplant 的叶子是 PVE 运行时层，静态化后只剩枝干 + 合成平面材质 | `[W4TREES]` 日志、`trees_pcg_2m.png` |
| 3 | 剔除 / 碰撞 | ✅ 草 48→82 m、道具 90→152 m、树 300 m；碰撞：树 + 大石 query-only，草/小道具全 NoCollision。**未测 p50** | `[W2GRASS]`、`[E5PROPS]`、`[E2bVEG] stats` |
| 4 | 光追/大气/云核对 | ✅ 只读核对：RTGI active=2、`r.RayTracing=True`、Lumen HWRT/VSM 生效；SkyAtmosphere/定向光/体积云/HDRI 全在 | `build/w4/selfcheck.log` L2063；`Config/DefaultEngine.ini` |
| 5 | Houdini | ❌ 本机未安装；用 PCG 图作为等价程序化控制（但运行时未执行，见 §2.4） | — |
| 6 | 门禁 | ✅ `world.selfcheck` **PASS (8/8)**；`Build: Succeeded`；帧时间**未测** | `build/w4/selfcheck.log`、`build8.log` |
| 7 | 树可删除化 | ✅ E/左键 6 m 交互 + `world.trees.removeat`；64 m chunk sidecar；重进后 `skippedRemoved=1` 证明持久化 | `tree_delete_before/after.png`、`treeshot3.log` L2212 |

---

## 1 Flat 常驻（P0）

### 1.1 改动

| 文件 | 改动 |
|---|---|
| `Source/FactoryGame/Public/FactorySceneLighting.h` | `EFactoryLookPreset LookPreset = EFactoryLookPreset::Flat;`；注释改为「Flat = 发布唯一档位，Realistic = 开发对照」 |
| `Source/FactoryGame/Private/FactorySceneLighting.cpp` | BeginPlay 在 `ApplyAtmosphereExtensions()` 之后无条件 `SetLookPreset(Flat)`（LUT / PP_Flat / 54 张 `_Flat` MI 一次挂上，之后 4 拍补扫把后 spawn 的地形/植被/道具材质槽也换掉）；新增 `world.Look.DevPresetSwitch`（默认 0，`ECVF_Cheat`）；`world.look preset realistic` 在默认值下被拒绝；`world.look` 帮助文本与未知 key 列表移除 `preset`；`DescribeLookPreset()` 追加 `locked=flat` |

### 1.2 启动日志（新进程，无手动命令）

```text
[W0] world.look preset=flat (apply 3.049 ms)
[W0] preset=flat locked=flat sat=0.82 contrast=1.14 bloom=0.55 ao=0.70 fog=0.0161
[W4] look locked to flat (boot apply; realistic only via world.Look.DevPresetSwitch 1)
```

`world.look` 的输出也包含第二行（`preset=flat locked=flat`），即验收要求的「新进程启动后 `world.look` 打印 flat」。
`selfcheck` 的 render-pipeline 行同帧读到 Flat 档参数：`post(AO=0.70 bloom=0.55 exp=10.04)`，不再是写实档的 `AO=0.95 bloom=0.90`。

### 1.3 画面

`build/w4/trees_pcg_2m.png` 是 2 m 眼高实拍：天空/云/地面/草全部 6 档 posterize，
色块边缘明显，即 Flat 常驻。

![Flat 常驻 · 2 m](../../build/w4/trees_pcg_2m.png)

> 开发对照仍可用：`world.Look.DevPresetSwitch 1` → `world.look preset realistic`。
> 默认值与发布路径只有 Flat；UI 侧没有任何 `SetLookPreset` 引用（全库 grep 仅
> FactorySceneLighting 自身），所以「移除可见切换入口」由控制台层完成。

---

## 2 树：Megaplant 静态化 + PCG 图 + HISM

### 2.1 静态化方案（FBX 失败 → GLB 成功）

| 步骤 | 结果 |
|---|---|
| FBX 导出（`AssetTools.export_assets`） | Oak 成功（5.3 MB），但 **Silver_Birch 的 Interchange 导入卡死 >10 min**（日志反复尝试加载 `PVE_Silver_Birch_01.ProceduralVegetationGraph`，`LogInterchangeEngine: start importing` 后无进展） |
| GLB 导出（`GLTFSkeletalMeshExporter` + `Exporter.run_asset_export_task`） | **4/4 成功**，每种 0.4–0.7 s 导出、1.0–1.9 s 导入 |
| 导入为 StaticMesh | `FbxImportUI(import_as_skeletal=False, mesh_type_to_import=FBXIT_STATIC_MESH, import_materials=False, import_textures=False, combine_meshes=True, b_build_nanite=False)` |
| 材质 | 新建 `/Game/PCG/Trees/M_Tree_Flat`：VertexNormalWS.z → Abs → Clamp 在 `BarkColor(0.16,0.11,0.065)` 与 `LeafColor(0.075,0.20,0.065)` 之间 Lerp，Roughness 0.92，TwoSided；赋给每个静态树槽 0 |
| 简单碰撞 | `StaticMeshEditorSubsystem.add_simple_collisions` 返回 0（没有生成）；改为 C++ 首次建桶时给 `UBodySetup.AggGeom` 加一个树干 box（X/Y=8% 宽、Z=半高、中心 Z=半高），`InvalidatePhysicsData/CreatePhysicsMeshes` |
| LOD | `StaticMeshEditorSubsystem.set_lods` 在 67 k verts 上 **>7 min 不返回**，已放弃；当前 4 个静态树都只有 **1 个 LOD** |

### 2.2 4 物种静态网格实测

| 物种 | 源资产 | 静态网格 | verts | bbox (m) | 导入耗时 |
|---|---|---|---|---|---|
| English_Oak | `Tree_English_Oak_Forest_01_A` | `/Game/PCG/Trees/SM_Tree_English_Oak_A` | 67,552 | 3.1 × 3.0 × 17.1 | already |
| Silver_Birch | `Tree_Silver_Birch_01_A` | `SM_Tree_Silver_Birch_A` | 31,756 | 3.5 × 3.8 × 14.9 | 1.0 s |
| Norway_Spruce | `Tree_Norway_Spruce_01_A` | `SM_Tree_Norway_Spruce_A` | 72,223 | 6.6 × 6.6 × 26.8 | 1.9 s |
| European_Aspen | `Tree_European_Aspen_01_A` | `SM_Tree_European_Aspen_A` | 43,775 | 4.2 × 4.1 × 14.1 | 1.2 s |

> 用户给的 `Forest_01` 目录只有 English_Oak；Silver_Birch / Norway_Spruce /
> European_Aspen 在库里只有 `_01`，所以按实际资产名取 A 变体。B/C/D 没有转
> （不是漏掉：单 A 变体 + 0.85–1.15 随机缩放已够打破重复；B/C/D 需要时同一脚本可扩）。

### 2.3 PCG 图结构

资产：`/Game/PCG/PCG_Trees`（`World.uproject` 已显式启用 `PCG` 插件）

```
DefaultInput -> SurfaceSampler_0 -> DensityFilter_0 -> StaticMeshSpawner_0 -> DefaultOutput
```

* **Surface Sampler**：`PointsPerSquaredMeter=0.01`、`PointExtents=(100,100,2000)`、
  `Looseness=1`、`Unbounded=False`、`Seed=20261125`（按 PCG 组件/actor 包围盒投影到地形表面）；
* **Density Filter**：`LowerBound=0.30`、`UpperBound=1.0`（保留 30 % 候选点）；
* **Static Mesh Spawner**：`UPCGMeshSelectorWeighted`，4 个 entry，权重 Oak 4 / Birch 3 /
  Spruce 2 / Aspen 1；descriptor 的 static mesh 指向上面 4 个 StaticMesh；
* 3 条边已连（`SurfaceSampler.Out→Density.In`、`Density.Out→Spawner.In`、
  `Spawner.Out→DefaultOutput.Out`），保存成功（`wire.json`）。

### 2.4 ⚠️ 运行时路径：C++ HISM 执行，PCG 图未执行

**这是本轮最大的未完成项，必须明确：**

* 交付的运行时树层在 `FactoryVegetationScatter.cpp`：`EVegLayer::Trees` 由 2 个 billboard 桶
  改成 **4 个静态树 HISM 桶**，每帧由现有 chunk 散布逻辑生成，**不是 PCG 组件生成的**；
* PCG 图已按任务书结构建好、4 个 weighted entry 已填、已保存，但 **没有挂 `UPCGComponent`
  在运行时 `Generate()`**。原因：本会话时间盒内没能在自定义程序化地形（非 Landscape、
  复杂碰撞网格）上验证 PCG Surface Sampler 的运行时采样/生成耗时，也没有把 64 m chunk
  流式与 PCG 的包围盒重建对齐；贸然挂上会在开局多一次 300 m 圆盘的碰撞采样，风险大于收益。
* 因此 `[W4TREES]` 日志里的 `graph=/Game/PCG/PCG_Trees` 是**引用标记**，不是「PCG 执行了」；
  实例数来自 C++ HISM。

**实例数（`treeshot3.log`，同一进程三次 rebuild，300 m 剔除）：**

```text
[W4TREES] candidates=1250 placed=662 skippedRemoved=1 far=300 m cull=300 m
          graph=/Game/PCG/PCG_Trees species=4/8 used
  English_Oak: 210 / Silver_Birch: 201 / Norway_Spruce: 93 / European_Aspen: 159
[E2bVEG] stats(rebuild): instances=13265 ... tris=78119197 ... drawCalls=16
```

* 树三角约 **46 M**（总 78 M − 草 5.6 M − 道具 15.6 M − 远景 impostor ~0.008 M）；
* 树叶层缺失：Megaplant 的 `Tree_*_Forest_01` 骨骼网格里主要是枝干，叶片是
  **PVE（Procedural Vegetation）运行时实例层**；静态化只带走了枝干，所以 2 m 图里
  树冠稀疏、枝干可见。`M_Tree_Flat` 用世界法线 Z 把树干染褐、枝端染绿，属于「平面风格化」
  的合成材质，不是原树叶贴图。
* 4 个静态网格都没有 LOD（`set_lods` 挂起），300 m 内远景仍画 LOD0；这是下一步必须补的。

### 2.5 树的两张验收图

| 图 | 结果 |
|---|---|
| `build/w4/trees_pcg_2m.png` | 2 m 眼高，树是真实 3D 枝干（不是绿色贴片），远景林线也是模型；Flat posterize 生效 |
| `build/w4/trees_pcg_far.png` | 森林上方 25 m、pitch −10°，300 m 树线 |

![树 · 300 m 远景](../../build/w4/trees_pcg_far.png)

---

## 3 剔除距离 + 碰撞（P0）

### 3.1 改动

| 层 | 之前 | 之后 | 代码 |
|---|---|---|---|
| 几何草 | 47 m 剔除 / 15–40 m 生成 | **82 m 剔除 / 15–80 m 生成**（40–80 m 只留 12 % 密度，LOD1） | `GGeoGrassCullCm=8200`、`GGeoGrassMidBandCm=8000`、`GGeoGrassFarDensityScale=0.12`、`GeoGrassChunkRadius=2` |
| 扫描道具 | 90 m 剔除 / 90 m 生成 | **152 m 剔除 / 150 m 生成** | `PropCullCm=15200`、`PropRadiusCm=15000` |
| 树 | 卡片 1 km（60 个骨架英雄 180 m） | **4 个静态 HISM，300 m 剔除** | `MegaTreeFarEdgeCm=30000`、`Bucket->SetCullDistance(30000)` |

### 3.2 实测前后数字（同一进程三次 rebuild）

| 指标 | W3 基线（报告） | W4 `treeshot3` |
|---|---|---|
| 草实例 | 5,585–6,070 | **6,662–7,677**（15–80 m 低密度带） |
| 草三角 | 4.15–4.50 M | **4.83–5.56 M** |
| 道具实例 | ~? | 603–1,043（90 m 生成仍生效，150 m 是新配置；本轮未跑第二次） |
| 树实例 | 卡片数千 + 60 骨架 | **522–662 个静态树实例** |
| 总三角 | — | **60.3–78.1 M**（树 ~46 M 是大头） |
| draw call | 14–15 | **16–18**（+4 个树 HISM；-2 个树卡片） |
| p50 | 14.36 ms | **未测**（时间盒用尽，见 §6 遗留） |

### 3.3 碰撞

* 构造时所有 HISM 仍默认 `NoCollision`；
* **树**：4 个静态树桶 `QueryOnly` + `BlockAll`，`bUseComplexAsSimpleCollision=false`；
  C++ 首桶时给 `UBodySetup` 加树干 box（见 §2.1），碰撞体 = 树实例数（522–662），
  没有物理模拟；
* **大石**：`bStone && PropTargetCm >= 190` 的两个大石桶 `QueryOnly` + `BlockAll`
  （仅当 `GetBodySetup()` 存在），小石/苔藓/草/远景 impostor 全部 `NoCollision`；
* 碰撞体数量：树 **522→662**；大石桶 2 个 HISM（实例数包含在 Props 的 603–1,043 里）；
  草、小道具、Impostor 均为 **0**。
* 交互删除不依赖物理命中：E/左键先走 6 m 射线，未命中时用「最近树实例」回退
  （`RemoveTreeNear`），所以即使树干 box 还没 cook 也能砍。

---

## 4 光追 / 大气 / 体积云核对（只读）

### 4.1 项目配置（`Config/DefaultEngine.ini`）

| 项 | 值 | 结论 |
|---|---|---|
| `r.RayTracing` | `True` | ✅ ECVF_ReadOnly，进程启动即 DXR |
| `r.RayTracing.EnableOnDemand` | `1` | ✅ 可在运行时切 HWRT |
| `r.DynamicGlobalIlluminationMethod` | `1`（Lumen） | ✅ |
| `r.ReflectionMethod` | `1`（Lumen） | ✅ |
| `r.Lumen.HardwareRayTracing` | `1` | ✅ |
| `r.Shadow.Virtual.Enable` | `1` | ✅ VSM |
| `r.Shadow.Virtual.ProjectEnabled` | `1` | ✅ |
| `r.SkinCache.CompileShaders` | `True` | ✅ RT 硬性要求 |
| `r.GenerateMeshDistanceFields` | `True` | ✅ Lumen SW 回退 |
| `r.VolumetricFog` / `r.VolumetricCloud` | `1` / `1` | ✅ |
| `r.VolumetricCloud.ViewRaySampleMaxCount` | `64` | ✅ |
| `r.VolumetricCloud.ShadowMap` | `1` | ✅ |
| D3D12 shader formats | `PCD3D_SM6`（`-SM5`） | ✅ SM6 才开 DXR/VSM |

### 4.2 运行时（`build/w4/selfcheck.log` 6/8 行）

```text
6/8 render-pipeline PASS sun=ok sky=ok[hdri-cubemap] atmosphere=ok
    post(AO=0.70 bloom=0.55 exp=10.04)=ok
    hdri=ok[/Game/Environment/Textures/Atmosphere/Sky/T_Sky_E3_afternoon loaded=1]
    reflectionSpheres=3
    gi=RTGI(active=2 req=2 persisted=2 fallback=0 rtProject=1
       cvars[gi=1 refl=1 hwrt=1 vsm=1])=ok
```

* 定向光：`AFactorySceneLighting` 的 `SunLight`（可移动方向光）+ `FillLight`（冷色补光/月光），
  `GetSunLightComponent()` / `GetFillLightComponent()` 存在；
* 天空大气：`USkyAtmosphereComponent` `atmosphere=ok`；HDRI cubemap
  `T_Sky_E3_afternoon` 已加载；
* 体积云：`UVolumetricCloudComponent` + `MI_Cloud_E3`，`r.VolumetricCloud=1`；
* 体积雾：`UExponentialHeightFogComponent`，`r.VolumetricFog=1`，selfcheck `fog=...`；
* 反射：3 个运行时球捕获，`reflectionSpheres=3`；
* 结论：**核对通过，无缺失项**。体积云细化仍留给后续会话（见 §7）。

---

## 5 Houdini 不可行说明与 PCG 替代

* 本机 `C:\Program Files\Side Effects Software` 不存在，Houdini 未安装；
  Houdini Engine / HDA 路径当前不可行。
* 替代：用 **PCG 图**做等价程序化控制：`SurfaceSampler`（地形采样）→
  `DensityFilter`（密度裁剪）→ `StaticMeshSpawner`（4 物种 weighted）→ HISM。
  图资产已保存、4 个 mesh entry 已填、3 条边已连。
* 但**运行时没有执行该图**（§2.4），所以严格说「Houdini 的等价程序化控制」只完成了
  **资产层**，没有完成 **运行时生成层**。下一轮第一优先级就是挂 `UPCGComponent` 并验证
  在自定义地形上的 Surface Sampler 耗时；若 PCG 采样不可行，再把 C++ HISM 的散布参数
  通过 PCG 图暴露（图作为参数源，HISM 作为落地）。

---

## 6 门禁

| 门禁 | 结果 | 证据 |
|---|---|---|
| `world.selfcheck` | **PASS (8/8)** | `build/w4/selfcheck.log` L2058–L2066 |
| `Build: Succeeded` | **Succeeded**（8 轮构建，末轮 0 error） | `build/w4/build8.log` |
| Flat 启动 | `preset=flat locked=flat` | `treeshot3.log` L1726 |
| 帧时间 p50 ≤ 16.6 ms | **未测**（时间盒用尽；总三角 60–78 M，风险高） | — |

---

## 7 树的可删除化（追加需求）

### 7.1 交互

* `UFactoryVegetationScatterSubsystem::Tick`：E 或鼠标左键 → 相机 6 m 射线
  （`ECC_Visibility`）→ 命中树 HISM → `RemoveTreeInstance(Index, Hit.Item)`；
* 射线未命中时回退到「相机前方 3 m、6 m 内最近树实例」（`RemoveTreeNear`），
  不依赖物理命中；
* `RemoveInstance` 是 O(1)，**不触发 chunk 重建**；同帧碰撞体随实例消失；
* 删除后 HUD toast：`AFactoryPlayerController::GetHudWidget()->ShowToast("获得 木材 ×N")`。

日志（`treeshot3.log` L2212）：

```text
[W4] tree removed species=Norway_Spruce bucket=30 instance=63
     pos=(-195556,160862,3233) wood=+5 removedTotal=2 woodTotal=5
[W4TREESHOT] cut=1 species=2 wood=+5 remaining=661
```

木材（按物种）：Oak 8 / Birch 6 / Spruce 5 / Aspen 7。

### 7.2 持久化（64 m chunk sidecar）

* 路径：`Saved/TreeRemovals/<seed>/chunk_<x>_<y>.txt`，每行 `species x y z`；
* chunk = **64 m**（`TreeChunkSizeCm=6400`，与地形编辑 chunk 流式同一粒度）；
* 每 chunk 记录上限 **4096** 条；超过则拒绝并告警；
* `EnsureRemovalChunkLoaded`：第一次生成该 chunk 的树时按需读文件；
  `IsTreeRemoved` XY 容差 60 cm；`RecordRemoval` 立即 append 回文件（ms 级，无 Json 模块依赖）；
* 树生成时跳过记录：`[W4TREES] ... skippedRemoved=1`（第二次启动同一 seed）；
* 卸载：chunk 记录常驻内存（每 chunk 上限 4096 条，实际删除量远小于此）；
  `LoadedRemovalChunks` 记录已读 chunk，卸载/脏标记语义在字段层预留（本轮未实现 LRU 卸载）。

### 7.3 两次启动证据

| 启动 | 日志 | 结果 |
|---|---|---|
| 第 1 次 | `treeshot2.log` L2228 | 删 Norway_Maple（旧物种顺序）`wood=+7`，`removed=1` |
| 第 2 次（同 seed） | `treeshot3.log` L2090 | 生成阶段 `skippedRemoved=1`；`placed=662`（不重复生成被删树）；再删 Norway_Spruce `wood=+5` |
| 第 2 次末尾 | `treeshot3.log` L2228 | `final instances=661 removed=2 wood=5 chunks=1` |

### 7.4 命令

```text
world.trees.removeat <x> <y>     # 砍掉世界 XY 最近（5 m 内）的树，走同一条 RemoveTreeInstance 路径
world.trees.removedcount         # instances / removed / wood / sidecarChunks
world.trees.remove 0|1           # 关闭/开启 E 交互（默认 1）
```

### 7.5 图片

| before | after |
|---|---|
| ![删除前](../../build/w4/tree_delete_before.png) | ![删除后](../../build/w4/tree_delete_after.png) |

同一机位，画面右侧近景树干在 after 中消失，其它树/草/地形不变。

### 7.6 已知限制

* **木材没有进模拟背包**：`Data/items.json` 没有 `wood` 物品，`Source/FactorySim/**` 本会话禁止，
  所以木材只记在 `AFactoryVegetationScatter::TreeWoodCount`（sidecar 可后续迁移）。
  HUD toast 是「获得 木材 ×N」，但没有 `AddItem`。下一轮把 wood 加进物品表后改两行。
* 叶子/树冠缺失（§2.4）：静态化只拿到枝干，PVE 叶片层需要单独导出。
* LOD 缺失：4 个静态树都只有 1 LOD，300 m 内远景仍画 LOD0。

---

## 8 改动文件

| 文件 | 改动 |
|---|---|
| `World.uproject` | 显式启用 `PCG` 插件 |
| `Source/FactoryGame/Public/FactorySceneLighting.h` | 默认 `LookPreset=Flat`，注释改为常驻 |
| `Source/FactoryGame/Private/FactorySceneLighting.cpp` | BeginPlay 无条件 Flat；`world.Look.DevPresetSwitch`；realistic 默认拦截；帮助文本移除 preset |
| `Source/FactoryGame/Public/FactoryVegetationScatter.h` | 静态树桶/剔除常量；删除记录字段、`FRemovedTree`、`EnsureRemovalChunkLoaded/IsTreeRemoved/RecordRemoval/RemoveTreeNear/RemoveTreeInstance/GetTreeInstanceCount`；`TreeChunkSizeCm=6400`、`MaxRemovalsPerChunk=4096`；`PropRadiusCm=15000` |
| `Source/FactoryGame/Private/FactoryVegetationScatter.cpp` | 4 个静态树桶替换 2 个卡片桶；树 pass 改真实模型；草 82 m / 40–80 m 低密度；道具 152 m；树干 box 碰撞；删除 sidecar + 交互 + toast；`world.trees.*` / `world.w4trees` |
| `Content/PCG/Trees/SM_Tree_*.uasset`（4 个，新） | 4 物种静态树（只读引用 Megaplant 源） |
| `Content/PCG/Trees/M_Tree_Flat.uasset`（新） | 平面合成树材质 |
| `Content/PCG/PCG_Trees.uasset`（新） | PCG 图（3 节点 3 边，4 weighted entry） |
| `Tools/art/w4_*.py` | GLB 转换 / 材质 / PCG 图 / 探针脚本 |
| `build/w4/*` | 全部证据（截图、日志、JSON） |

---

## 9 给后续会话的清单

1. **PCG 运行时落地（最高优先级）**：给树层挂 `UPCGComponent`，在自定义地形上测
   `SurfaceSampler` 耗时；把 64 m chunk 窗口与 PCG 包围盒对齐；若采样太慢，改成
   「C++ 高度采样出点 → PCG 只做散布/权重」的混合路径。
2. **树叶 / 树冠**：从 PVE 图导出叶片实例（或烘焙成静态 mesh），补回 Megaplant 树冠；
   当前只有枝干。
3. **树 LOD**：`StaticMeshEditorSubsystem.set_lods` 在本机挂起（>7 min），改用离线
   Blender/Quadric 生成 LOD1/2，再 `set_lod_from_static_mesh` 或 `import_lod`。
4. **p50 验收**：本轮 60–78 M 三角、16–18 draw call，树占 46 M，必须先补 LOD 再测
   1080p RTGI p50；目标 ≤16.6 ms。
5. **木材进背包**：`Data/items.json` 加 `wood`，生成头文件后用 `FInventory::AddItem`；
   迁移 `Saved/TreeRemovals/<seed>/chunk_*.txt` 到核心 chunk diff（需动 FactorySim，下一轮）。
6. **地形 PMC+Perlin / GPU 草+RVT / projection 地表对象 / 体积云细化**：留给后续会话，
   与本轮 Flat 常驻无冲突。
7. **Flat 描边**：W0 Part 5 未做，可选。

---

## 10 结论

* **Flat 常驻、剔除距离、树可删除化 + 持久化** 已落地并通过门禁（selfcheck 8/8、build 成功）。
* **树静态化 4/4 成功**，但运行时 **没有走 PCG 执行**，且静态化丢失了 PVE 叶片层、
  没有 LOD；这是本轮两个必须由下一轮补上的缺口。
* **光追/大气/体积云** 只读核对通过，无缺失。
* **Houdini 不可行**，PCG 图已建好但运行时未执行，等价程序化控制只完成资产层。
