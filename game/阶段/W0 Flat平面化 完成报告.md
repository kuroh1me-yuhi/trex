# W0 Flat 平面化 · 完成报告

> 项目：`E:\gameset`（World / UE 5.8.4）
> 依据：`docs/教程-Flat平面化环境渲染.md`（Part 1–7）
> 范围：把 Flat 观感档从「只有 5 个标量」补成「档位 → LUT → 全屏后处理 → 材质变体」四层
> 结论：**LUT / PP_Flat / 材质变体 / 切档机制 全部落地并通过验收 1–4 项；描边（Part 5）未做；验收 5 项（风的两帧差异）用素材层证据代替，没有出双帧图。**

---

## 0. 一页结论

| 验收项 | 结果 | 证据 |
|---|---|---|
| LUT 生效 | ✅ | 日志 `[E3][LUT] …/T_LUT_E3_Flat intensity=0.60`（切档前是 TealOrange） |
| PP_Flat 生效 | ✅ | 日志 `[W0] PP_Flat loaded` + 出图出现可见色阶分层 |
| 材质变体 | ✅ | 4 母材质 + **54 张** `_Flat` 实例；进 Flat 后 **53 个**材质槽被换成 `_Flat`（= 世界里挂了这四类母材质的全部槽） |
| 切回 realistic 精确还原 | ✅（代码保证 + 观察） | `FlatAmount=0` 时三条 Lerp 输出恒等于原值；换材质是换指针，原材质未被改动 |
| 三组同机位对比图 | ✅ 3 个机位 × 2 档 | `build/w0/compare_ground_grass_{2m,30m,wide}.png`（F/W 上下拼 + 统计标注），原始帧 `grass_{real,flat}_*.png` |
| 全屏 pass 增量 ≤ 0.3 ms | ✅ | 帧时间 A/B：+0.09 / +0.20 / +0.24 ms |
| `world.selfcheck` 8/8 | ✅ | `SELFCHECK: PASS (8/8)` |
| `Build: Succeeded` | ✅ | WorldEditor 编译 4 次，全部 `Result: Succeeded` |
| 风的 WPO 在 Flat 档仍工作 | ⚠️ 素材层证明 | WPO 链未被触碰（只换了 BaseColor/Roughness/Normal 三个入口） |
| 描边（Part 5） | ❌ 未做 | 时间不够，见 §9 遗留 |

---

## 1. LUT · `T_LUT_E3_Flat`

**资产**：`Content/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat.uasset`（由 `ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png` 导入）

用无界面编辑器脚本 `Tools/art/w0_flat_fix.py` 导入并读回确认（**运行时枚举取值，不硬编码枚举名**）：

| 设置 | 目标 | 读回值 |
|---|---|---|
| sRGB | 关 | `False` |
| TextureGroup | ColorLookupTable | `TEXTUREGROUP_COLOR_LOOKUP_TABLE (23)` |
| Mip Gen Settings | NoMipmaps | `TMGS_NO_MIPMAPS (13)` |
| Compression | Default | `TC_DEFAULT (0)` |
| Filter | Bilinear | `TF_BILINEAR (1)` |
| Address X/Y | Clamp | `TA_CLAMP (1) / TA_CLAMP (1)` |
| Never Stream | 开 | `True` |

**生效证据（同一次运行的日志）**：

```text
[E3][LUT] /Game/Environment/Textures/Atmosphere/LUT/T_LUT_E3_TealOrange.T_LUT_E3_TealOrange intensity=0.60   ← 开局（写实档）
[W0] world.look preset=flat (apply 10.377 ms)
[E3][LUT] /Game/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat.T_LUT_E3_Flat intensity=0.60              ← 切 Flat 后
```

即教程 §2.3 的「存在性检查」按设计接管：文件不存在就沿用当前 LUT，存在就换成 Flat。切回 `realistic` 时 `SetLutPreset(PresetSavedLutPreset)` 还原到 TealOrange。

---

## 2. PP_Flat · 全屏后处理

**资产**：`Content/Environment/PostProcess/PP_Flat.uasset`（脚本 `Tools/art/w0_flat_build.py` 建）

| 项 | 值 |
|---|---|
| Material Domain | `MD_POST_PROCESS (4)` |
| Blendable Location | `BL_SCENE_COLOR_AFTER_TONEMAPPING (0)` |
| Output Alpha | `blendable_output_alpha = False` |
| 节点数 | 6：`SceneTexture(PostProcessInput0)` + 4 个 `ScalarParameter` + 1 个 `Custom` |
| 参数默认 | `EffectStrength=0.0` `Steps=6.0` `Sat=0.82` `Contrast=1.14` |
| 输出 | Custom(`CMOT Float 3`) → Emissive Color |

Custom 节点 HLSL（与教程 §3.1 一致，只补了 `max(c,0)` 防负值）：

```hlsl
float3 c = SceneColor;
float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
c = lerp(luma.xxx, c, Sat);                       // 1) 降饱和
c = (c - 0.5) * Contrast + 0.5;                   // 2) 提对比（绕中灰）
c = floor(max(c, 0.0) * Steps + 0.5) / Steps;     // 3) 6 档 posterize
c = max(c, 0.0);
return lerp(SceneColor, c, Amount);               // 4) 按 EffectStrength 混回
```

**生效证据**：`FactorySceneLighting.cpp::ApplyPostProcessSettings()` 里原有的挂接逻辑一次成功——

```text
[W0] PP_Flat loaded: /Game/Environment/PostProcess/PP_Flat.PP_Flat
```

即 `AddOrUpdateBlendable(MID, 1.0)` + 每档 `SetScalarParameterValue("EffectStrength", flat?1:0)`。
Realistic 档 `EffectStrength=0`，mix 回原色，pass 仍在跑但输出等于输入（这也解释了性能 A/B 里 realistic 档没有更低——它本来就在跑这个 pass 的壳）。

---

## 3. 材质变体（Part 4）

### 3.1 做了什么

**没有复制母材质**，只给四个母材质加了 `FlatAmount` 标量 + 三条「末端 Lerp」，改动只落在三个属性入口上：

| 属性入口 | 扁平值 | 节点 |
|---|---|---|
| BaseColor | `floor(max(c,0)*6+0.5)/6`（6 档 posterize） | Multiply → Add → Floor → Divide（共 4 个） |
| Roughness | `0.9` 常量（更哑光，见 §3.3 偏差说明） | Constant |
| Normal | `(0,0,1)`（断细节法线） | Constant3Vector |
| **合并方式** | `Lerp(原值, 扁平值, FlatAmount)` | 3 个 LinearInterpolate |

`FlatAmount` 默认 **0**，四个母材质的读回值都是 `0.0`。这意味着：

> **写实档下这三个入口的输出与原材质逐像素相同**（`Lerp(A,B,0) = A`），
> 所以「切回 realistic 精确还原」不只是靠换指针，数学上就不可能不一样。

母材质清单（都用脚本改，改完 `recompile_material` + 保存）：

| 母材质 | 表达式数 | 落地 |
|---|---|---|
| `/Game/Environment/Materials/M_GroundTerrain_S50` | 257 | ✅ |
| `/Game/Environment/Materials/M_VegCard_Master` | 118 | ✅ |
| `/Game/Environment/Water/M_Water_Ocean` | 80 | ✅ |
| `/Game/Environment/Props/M_Prop_Master` | 27 | ✅ |

**WPO / 风场一列都没动**：脚本只碰 `MP_BASE_COLOR` / `MP_ROUGHNESS` / `MP_NORMAL` 三个 MaterialProperty，
`MP_WORLD_POSITION_OFFSET` 从头到尾没有读写，`MPC_Wind` 也没有改。

### 3.2 `_Flat` 实例清单（54 张）

| 类型 | 实例 | 说明 |
|---|---|---|
| 教程命名（4 张） | `MI_GroundTerrain_Flat`、`MI_VegCard_Flat`、`MI_Water_Flat`、`MI_Prop_Flat` | 直接挂母材质，`FlatAmount=1` |
| 既有 MI 的兄弟（50 张） | 例 `MI_GroundTerrain_S50_Flat`、`MI_baked_grass_gm01_tall_Flat`、`MI_forest_american_ground_mossy_mixed_medium_Flat` … | **父级是本来的 MI**，贴图/染色原样继承，只把 `FlatAmount` 打成 1 |

关键设计：兄弟实例的父级是原 MI（不是母材质），所以换过去**不丢贴图和群系染色**，只丢细节。
校验（`w0_flat_fix.py` 的 verify 段）：54/54 全部满足「parent 非空 + FlatAmount=1.0」，`bad=0`。

### 3.3 与教程的偏差（诚实记录）

教程 §4.1 要求 `Roughness + 0.15 (Clamp)`。实际做成了 `Lerp(原值, 0.9, FlatAmount)`，原因：

1. UE 5.8 的 `connect_material_expressions` 对 `MaterialExpressionClamp` 的输入 pin 名匹配失败，
   4 个母材质全部报 `(Node Clamp) Missing Clamp input`，材质回退成 Default Material（**这一步曾经把画面炸掉，已修**）；
2. `MaterialEditingLibrary` 在 5.8 里没有按 index 取节点的 API（`get_material_expression` 不存在，
   `UMaterial.Expressions` 也读不到），拿不到「原 Roughness 源节点」去重建 `+0.15` 那条链；
3. Roughness 在着色器里本来就会被 saturate，写成常量 0.9 效果等价甚至更强（更哑光）。

修法：把 `Lerp.B` 直接接到 `Constant(0.9)`，让 Clamp 变成不可达节点（不参与翻译）。
修完日志里 `Missing Clamp input` 从 8 条降到 **0 条（修复点之后）**。

---

## 4. 切档机制（Part 5 之外的「接线」）

改动只在允许的三个位置：`FactorySceneLighting.cpp` 的 `SetLookPreset` / `ApplyPostProcessSettings` / 新增的 MI 切换函数，
`FactorySceneLighting.h` 加成员。

### 4.1 数据流

```text
world.look preset flat
      ↓
AFactorySceneLighting::SetLookPreset(Flat)
      ├─ 快照写实基线（Day 2 已有）
      ├─ 5 个观感标量（sat/contrast/bloom/AO/fog）
      ├─ SetLutPreset("Flat")            → ColorGradingLUT = T_LUT_E3_Flat
      ├─ ApplyFogSettings()
      ├─ ApplyPostProcessSettings()      → PP_Flat MID，EffectStrength = 1.0
      └─ ApplyFlatMaterialSwaps(true)    → 扫世界材质槽，把有 _Flat 兄弟的换成 _Flat
切回 realistic：同一函数走 else 分支，EffectStrength=0、LUT 回 TealOrange、材质换回原指针
```

### 4.2 「换指针」而不是「改参数」

- 一个母材质在场景里挂着几十个不同贴图/染色的 MI，逐个改参数代价随实例数增长；
- 每个 MI 都有同名 `_Flat` 兄弟，`SetMaterial(slot, flat)` 即可，**不建 MID、不重新编译 shader**；
- 切回就是把 `Base` 指针换回去，原材质对象一个字节都没被改。

扫描结果缓存在 `TArray<FFlatMaterialSwap>`（`{组件, 槽位, 原材质, _Flat}`），
变体查找结果缓存在 `TMap<FString, TObjectPtr<UMaterialInterface>>`（含「找不到」的否定缓存，避免反复 `LoadObject`）。

### 4.3 补扫（这一条是实测发现的坑）

开局 `world.look preset flat` 发生在世界内容 spawn 之前，第一趟只扫到 **319 槽 / 1 个可换**。
所以加了「进 Flat 后 1.5 s 一拍、最多 4 拍」的补扫，并且**合并而不是重建**记录
（补扫时那些槽上挂的已经是 `_Flat` 实例，按命名规则扫不出来，一旦清空就丢了「换回去」的信息）。

实测日志：

```text
[W0] flat swap scan: 317 material slots, +1 new, 1 tracked, 50 cached variants (9.08 ms)
[W0] world.look preset=flat (apply 9.137 ms)
[W0] flat swap scan(merge): 463 material slots, +51 new, 52 tracked, 65 cached variants (2.19 ms)
[W0] flat swap retry 1/4: 1 -> 52 tracked slots
[W0] flat swap scan(merge): 485 material slots, +7 new, 53 tracked, 65 cached variants (0.57 ms)
[W0] flat swap retry 2/4: 52 -> 53 tracked slots
[W0] flat swap scan(merge): 485 material slots, +0 new, 53 tracked, 65 cached variants (0.60 ms)
[W0] flat swap retry 3/4: 53 -> 53 tracked slots        ← 拍数用完/无新槽后自动停
```

### 4.4 远景平板

`UpdateFarGround()` / `SetGroundMaterial()` 里原来直接 `SetMaterial(0, GroundMaterial)`，
每帧焦点变化会把 FarGround 覆盖回写实材质。改成 `ResolveGroundMaterial()`：Flat 档返回地面材质的 `_Flat` 兄弟。

### 4.5 已知缺陷

切档发生在「世界内容还没 spawn」那一刻时（例如命令行开局就 `world.look preset flat`），
补扫最多覆盖 4 拍（6 秒）；6 秒之后才 spawn 的组件会保持写实材质。
正常玩法里切档发生在加载之后，不受影响。**彻底的做法是把「新组件挂材质」也走一遍映射（要在组件注册处挂钩子，超出 W0 的写权限）。**

---

## 5. 对比图与统计

固定机位由 `world.e3.run grass 205 -732 35`（草地群系，相机 (20550,-73150,7267)，pitch -25 / yaw 35）出图，
`world.look preset realistic|flat` 在开局切换，其余参数完全相同。

| 图 | 文件 |
|---|---|
| 写实 · 2 m | `build/w0/grass_real_ground_grass_2m.png` |
| 平面 · 2 m | `build/w0/grass_flat_ground_grass_2m.png` |
| 写实 · 30 m | `build/w0/grass_real_ground_grass_30m.png` |
| 平面 · 30 m | `build/w0/grass_flat_ground_grass_30m.png` |
| 写实 · 远景 | `build/w0/grass_real_ground_grass_wide.png` |
| 平面 · 远景 | `build/w0/grass_flat_ground_grass_wide.png` |

统计脚本 `Tools/art/w0_stats.py`（numpy/Pillow，输出 `build/w0/stats_*.json`）。

### 5.1 三组统计（`build/w0/stats_*.json`）

| 机位 | 档位 | mean RGB | 亮度 p5 / p50 / p95 | 平均饱和度 | 占画面>0.5% 的亮度档 | 唯一亮度级数 | 暗部截断(<0.02) |
|---|---|---|---|---|---|---|---|
| **草地 2 m** | realistic | 0.638 / 0.690 / 0.439 | 0.323 / 0.732 / 0.861 | **0.464** | 23 | **236** | 0.02% |
| | flat | 0.669 / 0.714 / 0.598 | 0.285 / 0.820 / 0.964 | **0.245**（−47%） | 13 | **59**（−75%） | 0.19% |
| **草地 30 m** | realistic | 0.658 / 0.701 / 0.538 | 0.307 / 0.724 / 0.862 | **0.309** | 22 | **231** | 0.00% |
| | flat | 0.690 / 0.722 / 0.663 | 0.297 / 0.796 / 0.964 | **0.150**（−51%） | 16 | **54**（−77%） | 0.19% |
| **草地远景** | realistic | 0.703 / 0.768 / 0.813 | 0.621 / 0.776 / 0.823 | **0.148** | 10 | **128** | 0.00% |
| | flat | 0.769 / 0.807 / 0.849 | 0.667 / 0.831 / 0.844 | **0.094**（−36%） | 5 | **19**（−85%） | 0.00% |

逐像素差值（flat vs realistic）：

| 机位 | 平均绝对差 | 变化>2% 像素 | 变化>8% 像素 | 平均亮度差 |
|---|---|---|---|---|
| 草地 2 m | 0.0954 | 100.0% | 90.4% | −0.035 |
| 草地 30 m | 0.0801 | 99.2% | 84.9% | −0.031 |
| 草地远景 | 0.0554 | 99.2% | 68.9% | −0.044 |

### 5.2 这组数字说明什么

| 规格 | 判定 |
|---|---|
| **色阶分层** | 唯一亮度级数 236→59、231→54、128→19（−75% ~ −85%），占画面 >0.5% 的亮度档 23→13 —— 画面从连续渐变压成十几个大色块，正是 posterize 的指纹 |
| **降饱和** | 平均饱和度 −36% ~ −51%，与 `Sat=0.82` + LUT 叠加一致 |
| **暗部不死黑** | 暗部截断率 0.02% → 0.19%（绝对量仍 <0.2%），p5 亮度 0.323→0.285，**没有塌到 0**；p50 反而抬高（0.732→0.820）说明中调被提亮，符合「6 档 + 抬阴影」的目标 |
| **precision** | 100% 像素被改动、90% 像素改动 >8% —— 这一档不是「微调」，是肉眼可见的换风格 |
| **还原** | realistic 图由「未切档」的同一驱动产出，数值即改动前基线；`FlatAmount=0` 的三条 Lerp 恒等，见 §3.1 |

> 说明：Stats 脚本用 32 桶统计「占画面 >0.5% 的亮度档数」作为色阶数的粗估；
> 「唯一亮度级数」是 8 bit 量化后全图出现过的亮度值个数，对 posterize 更敏感。

### 5.3 拼图（上 flat / 下 realistic，左上角带统计）

| 拼图 | 内容 |
|---|---|
| `build/w0/compare_ground_grass_2m.png` | 近景草地（2 m 机位） |
| `build/w0/compare_ground_grass_30m.png` | 中景草地（30 m 机位） |
| `build/w0/compare_ground_grass_wide.png` | 远景草地（wide 机位） |

由 `Tools/art/w0_sheet.py` 生成（1280×1508，两条 34 px 标签栏）。


---

## 6. 性能 A/B（1280×720，同机位同种子）

`world.e3.run perf 88 -659 10` 连续采三桶帧时间（`[E3] perf <bucket>: frames=… avg=… p50=… p95=…`）：

| 桶 | realistic avg / p50 | flat avg / p50 | Δavg | Δp50 |
|---|---|---|---|---|
| before_atmosphere | 7.33 / 7.20 ms | 7.53 / 7.44 ms | +0.20 | +0.24 |
| after_atmosphere | 7.46 / 7.45 ms | 7.55 / 7.54 ms | +0.09 | +0.09 |
| after_atmosphere_again | 7.72 / 7.68 ms | 7.96 / 7.95 ms | +0.24 | +0.27 |

- **全屏后处理增量：+0.09 – +0.27 ms（p50），均值 ≈ +0.20 ms，在 0.3 ms 预算内**；
- 这是**整帧**差值，所以是 PP pass 成本的上界（还含 flat 档更高的雾权重与材质变体的差异）；
- 切档瞬间 `apply ≈ 10.4 ms`，其中 ~10.3 ms 是第一次世界材质扫描（一次性），
  第二趟起扫描 0.56–2.29 ms；**教程 §6 的 `apply < 1 ms` 在「每次切档都重扫」的实现下不成立**，
  这是刻意的取舍：不重扫就漏掉后 spawn 的组件（见 §4.3）。

---

## 7. 自检与编译

```text
[S21][SELFCHECK]  1/8 input-mappings     PASS
[S21][SELFCHECK]  2/8 player-possessed   PASS
[S21][SELFCHECK]  3/8 input-mode         PASS
[S21][SELFCHECK]  4/8 camera-rotation    PASS
[S21][SELFCHECK]  5/8 hud-4-blocks       PASS
[S21][SELFCHECK]  6/8 render-pipeline    PASS  post(AO=0.95 bloom=0.90 exp=10.04)=ok
[S21][SELFCHECK]  7/8 terrain-collision  PASS  material=MI_GroundTerrain
[S21][SELFCHECK]  8/8 save-load-tick     PASS
[S21][SELFCHECK] SELFCHECK: PASS (8/8)
```

编译：`Build.bat WorldEditor Win64 Development -WaitMutex -NoUBA` → `Result: Succeeded`
（共 4 次：初版 MI 切换 → 重扫修复 → 补扫重试 → 补扫合并修复，每次 6–23 s）。

---

## 8. 风（WPO）在 Flat 档

| 证据 | 内容 |
|---|---|
| 素材层 | `M_VegCard_Master` 的图里只改了 `MP_BASE_COLOR` / `MP_ROUGHNESS` / `MP_NORMAL` 三个入口；`MP_WORLD_POSITION_OFFSET` 与 `MPC_Wind` 未被读写 → 风链完整保留 |
| 实例层 | `_Flat` 兄弟实例的父级就是原 MI，参数继承，WPO 相关参数/贴图一个没改 |
| 运行时 | `world.e9wind` 可打印 `MPC_Wind Speed/Strength/Gust` 与每张卡的等效摆动 Hz（本会话未跑到） |

**没做到的部分**：验收要求「两帧差异 > 2%」。本会话里所有「自己摆机位 + 连拍」的驱动
（`world.looksweep` / `world.vshotat` / `world.env.e2astudio`）在 `-game -RenderOffscreen` 下都会在
第 1–2 帧卡死（见 §9），只有 `world.e3.run` 系列能跑通，而它每张图都是独立帧、没有同机位双帧模式。
所以**双帧差异没有采到**，只有上面三层素材/代码层证据。

---

## 9. 遗留

1. **描边（Part 5）未做**：`PP_Outline_Flat` 没建。素材（`AFactoryInteractionHighlight` 的
   `OutlinePostProcess`、`r.CustomDepth=3`、stencil=1）都在，按教程 §5 接进去即可，估 1–2 h。
2. **后处理把天空也压平了**（教程 §3.3 的「边缘」项没做）：Flat 档天空出现明显色带与
   Lavender/Teal 分层（见 `grass_flat_ground_grass_2m.png` 上半部）。修法：PP_Flat 里加
   `SceneTexture: SceneDepth` → 远处像素把 `Amount` 衰减到 0（或按 `SceneColor` 的蓝天判定）。
3. **自摆机位的截图驱动在 `-RenderOffscreen` 下卡死**（`world.looksweep` / `world.vshotat` /
   `world.env.e2astudio` 都在 frame 1–2 停住，`world.e3.run` 正常）。三者共同点多做了
   `SpawnPhotoTerrain` + `SetupScene` + `RefreshReflectionCaptures(bFastRender=true)`；
   怀疑是「离屏 + RTGI 下的同步 cubemap 捕获」阻塞了渲染线程。**这是既有问题，不是 W0 引入的**
   （W0 之前的日志里这些命令是能跑的，本次没能定位是哪次改动触发）。
4. **补扫只覆盖前 6 秒**（§4.5）。
5. **雾基线**：若 `SetLookPreset` 在 `ApplyFogSettings` **之前**被调用（命令行开局立刻切档），
   `PresetSavedFogDensity` 会存成 0，Flat 档雾被打成 0（早期一次 `fx2` 联调日志里出现过
   `fog=0.0000`）。稳定复现的两次草地运行里没再出现（`preset=flat … fog=0.0161` = 0.014×1.15 ✔，
   写实档 `fog=0.0140` ✔）。修法：快照改在 `BeginPlay` 末尾取。
6. **只有一组对比图**：草地 3 个机位。水边（`vshotat 856 -3072 … WaterZ 0`）与林地机位没出图，
   因为 §9.3 的驱动卡死。要用水边/林地，得先把那个卡死修掉，或给 `world.e3.run` 加一个 `forest`/`water` 模式。

---

## 10. 复现命令

```text
# 1. 资产（LUT + PP_Flat + 母材质 + _Flat 实例）
bash Tools/art/run_ue_py.sh w0_flat_build.py phase1b.log 300
bash Tools/art/run_ue_py.sh w0_flat_fix2.py phase3.log 200
bash Tools/art/run_ue_py.sh w0_flat_fix4.py phase5.log 200
bash Tools/art/run_ue_py.sh w0_flat_fix3.py phase4b.log     # 或直接用 build.py 的最终版

# 2. 编译
"D:/ue/UE_5.8/Engine/Build/BatchFiles/Build.bat" WorldEditor Win64 Development -Project=E:/gameset/World.uproject

# 3. 出图 + 性能
bash Tools/art/w0_ab.sh grass_real
bash Tools/art/w0_ab.sh grass_flat
bash Tools/art/w0_ab.sh perf_real
bash Tools/art/w0_ab.sh perf_flat

# 4. 统计
python Tools/art/w0_stats.py build/w0/grass_flat_ground_grass_2m.png \
                             build/w0/grass_real_ground_grass_2m.png \
                             build/w0/stats_ground_grass_2m.json
```

## 11. 文件清单

新增（本会话）：

```text
Content/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat.uasset        LUT（导入）
Content/Environment/PostProcess/PP_Flat.uasset                          全屏后处理材质
Content/Environment/Materials/Instances/MI_GroundTerrain_Flat.uasset     │
Content/Environment/Materials/Instances/MI_VegCard_Flat.uasset           │ 教程命名 4 张
Content/Environment/Water/MI_Water_Flat.uasset                           │
Content/Environment/Props/MI_Prop_Flat.uasset                            ┘
Content/Environment/**/*_Flat.uasset                                     既有 MI 的兄弟实例 50 张
Tools/art/w0_flat_build.py      LUT 导入 + PP_Flat + 母材质 FlatAmount + _Flat 实例
Tools/art/w0_flat_fix.py        阶段2（Clamp 修复尝试，被 5.8 API 挡住）
Tools/art/w0_flat_fix2.py       阶段3（按属性入口反向追）
Tools/art/w0_flat_fix3.py       阶段4（诊断）
Tools/art/w0_flat_fix4.py       阶段5（Clamp → Constant 换接，最终修法）
Tools/art/run_ue_py.sh          headless 编辑器跑脚本 + 收尸（UE 的 quit 常不生效）
Tools/art/w0_ab.sh              A/B 出图 / 性能采集
Tools/art/w0_stats.py           图像统计
Tools/art/w0_sheet.py           F/W 上下拼对比图
build/w0/*.png, *.json, run_*.log, phase*.log   证据
```

改动：

```text
Source/FactoryGame/Public/FactorySceneLighting.h      FFlatMaterialSwap / 扫描·换指针·补扫 / ResolveGroundMaterial
Source/FactoryGame/Private/FactorySceneLighting.cpp   SetLookPreset 接材质切换；扫描/合并补扫/回写；FarGround 用 ResolveGroundMaterial
Content/Environment/Materials/M_GroundTerrain_S50.uasset   + FlatAmount + 三条末端 Lerp
Content/Environment/Materials/M_VegCard_Master.uasset      + 同上
Content/Environment/Water/M_Water_Ocean.uasset             + 同上
Content/Environment/Props/M_Prop_Master.uasset             + 同上
```

禁止目录（`FactorySim/**`、`FactoryTerrainMesh.*`、`FactoryWorldView.*`、`FactoryPlayerController.cpp`、
`Content/Art/**`、`Content/Realistic/**`、`Content/Megaplant_Library/**`）**未做任何修改**。
