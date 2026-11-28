# 教程 · 给 world 做一套「Flat 平面化」环境渲染

> 适用：UE 5.8.4 / `E:\gameset`（world）
> 读完能独立完成：档位开关 → 调色 LUT → 全屏后处理 → 四类材质变体 → 描边 → 性能核对 → 出图
> 预计：**档位 + LUT 半天**（已替你做完），**后处理半天**，**材质变体 2–3 天**

![LUT 前后对比](assets/TA-W0/lut_preview.png)

左边是中性灰阶，右边是 Flat LUT 处理后的：**6 档色阶 + 降饱和 + 提对比 + 抬阴影**。这就是"带点平面"的全部秘密——不是加特效，是**把写实档压平一层**。

---

## 0. 先理解结构：四层，各管一段

| 层 | 管什么 | 落到哪 | 现在的状态 |
|---|---|---|---|
| ① 档位开关 | 谁说了算、可回退 | `AFactorySceneLighting::SetLookPreset()` | ✅ 已完成 |
| ② 调色 LUT | 全局色阶/饱和/对比 | `T_LUT_E3_Flat`（256×16） | ✅ 图已生成，待导入 |
| ③ 全屏后处理 | 逐像素压平（posterize） | `PP_Flat` 材质 | 🔧 代码已预埋，待建资产 |
| ④ 材质变体 | 局部细节压平 | `M_*_Flat` 系列 | ⬜ Day 6–10 做 |

**为什么要分四层**：LUT 改全局色调（便宜、一次到位），后处理改逐像素（可做色阶分层），材质变体改局部（关掉法线细节）。三层叠加才像"平面化"，任何一层单独用都会显得脏或假。

---

## Part 1 · 档位开关（已完成，先学会怎么用）

### 怎么切

```text
world.look                          # 打印当前档位与数值
world.look preset flat              # 切到平面化档
world.look preset realistic         # 切回写实档
```

日志会打印：

```text
[W0] world.look preset=flat (apply 0.0xx ms)
[W0] preset=flat sat=0.82 contrast=1.14 bloom=0.55 ao=0.70 fog=0.0161
```

### 为什么切档是安全的

- 只改 5 个标量 → **不新增 render pass**，稳态零开销；
- 首次切档先把写实档数值存进快照（`PresetSaved*`），切回是**原样恢复**，不是写死默认值；
- 切换不走 `ReapplyLook()` 全量重刷，只刷雾 + 后处理，**不触发 SkyLight cubemap 重捕获**。

代码位置：`Source/FactoryGame/Public/FactorySceneLighting.h:44`（枚举）、`:326`（属性）、`Private/FactorySceneLighting.cpp:1797`（实现）。

---

## Part 2 · 调色 LUT（图已生成，你只需导入）

### 2.1 已经做好的东西

| 文件 | 说明 |
|---|---|
| `Tools/art/make_flat_lut.py` | 新增工具：把"降饱和 + 提对比 + 6 档色阶 + 抬阴影"烘成 `.cube` |
| `build/e3/LUT_Flat_33.cube` | 33³ LUT（已生成） |
| `ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png` | **256×16 条带图（已生成）**，UE 认的布局：`x = blue*16 + red, y = green` |

改成别的口味只要改参数重跑：

```bash
python Tools/art/make_flat_lut.py build/e3/LUT_Flat_33.cube --steps 5 --sat 0.78 --contrast 1.20
python Tools/art/e3_lut_strip.py build/e3/LUT_Flat_33.cube ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png
```

### 2.2 导入 UE（唯一的手工步骤）

1. 把 `ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png` 拖进 Content Browser，放到
   `Content/Environment/Textures/Atmosphere/LUT/`
2. 重命名为 **`T_LUT_E3_Flat`**（名字必须完全一致，代码按 `T_LUT_E3_%s` 拼路径）
3. 双击打开，改三个设置：
   - **sRGB**：取消勾选（LUT 是线性）
   - **Mip Gen Settings**：`NoMipmaps`
   - **Compression Settings**：`Default`（或 `None`，别用 DXT，会串色）
4. 保存

### 2.3 为什么导入后就生效

`SetLookPreset()` 里已经预埋了"存在性检查"：

```cpp
const TCHAR* FlatLut = TEXT("/Game/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat.T_LUT_E3_Flat");
if (LoadObject<UTexture2D>(nullptr, FlatLut) != nullptr)
{
    SetLutPreset(TEXT("Flat"));     // 找到才切，找不到就沿用当前 LUT
}
```

所以：**没导入时不会把调色打断成 identity**，导入 + 重启编辑器后自动接管，不用再改代码。切回 Realistic 会还原到进 Flat 之前的 LUT（默认 `TealOrange`）。

### 2.4 验收

- `world.look preset flat` 后画面出现可见的色阶分层，暗部不死黑；
- 切回 `realistic`，色调精确回到原样；
- 日志里 LUT 加载无 warning。

---

## Part 3 · PP_Flat 全屏后处理（今天做这个）

LUT 只能做"全局曲线"，做不出**逐像素色阶**。后处理补这一层。

### 3.1 建材质

1. `Content/Environment/PostProcess/` 新建文件夹（如无），右键 → **Material**，命名 **`PP_Flat`**
2. 打开材质，Details 里设：
   - **Material Domain** = `Post Process`
   - **Blendable Location** = `After Tonemapping`
   - **Output Alpha** = 不勾
3. 加节点（推荐用 Custom 节点省事）：

   - `SceneTexture` 节点，**Scene Texture Id = PostProcessInput0** → 接 Custom 的 `SceneColor`
   - 三个 `ScalarParameter`：`EffectStrength`(默认 0)、`Steps`(6)、`Sat`(0.82)，以及 `Contrast`(1.14)
   - **Custom 节点**，输入 `SceneColor / Amount / Steps / Sat / Contrast`，输出类型 `CMOT Float 3`：

```hlsl
float3 c = SceneColor;
float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
c = lerp(luma.xxx, c, Sat);          // 降饱和
c = (c - 0.5) * Contrast + 0.5;      // 提对比
c = floor(max(c, 0) * Steps + 0.5) / Steps;  // 色阶分层
return lerp(SceneColor, c, Amount);  // 按 EffectStrength 混回
```

4. Custom 输出 → **Emissive Color** → 保存

> 不想写 HLSL 的话：`Lerp`（原色/降饱和）→ `Multiply`+`Add` 做对比 → `Floor`+`Divide` 做分层 → 再一个 `Lerp` 按 `EffectStrength` 混回，效果等价。

### 3.2 代码已经接好了

`ApplyPostProcessSettings()` 末尾（`FactorySceneLighting.cpp`）会自动：

- 加载 `PP_Flat` → 建 MID（找不到只告警一次，不影响写实档）；
- 每帧不用管，只在重刷时：`SetScalarParameterValue("EffectStrength", Flat ? 1.0 : 0.0)`；
- `PostProcess->AddOrUpdateBlendable(MID, 1.0)`。

所以**建好资产 + 重启编辑器**，`world.look preset flat` 就自动带上后处理，不需要再改代码。

### 3.3 验收

| 项 | 通过标准 |
|---|---|
| Flat 档 | 画面出现 6 档分层，但暗部细节还在（不糊成黑块） |
| Realistic 档 | **完全无变化**（EffectStrength=0，材质仍挂但 mix 到 0） |
| 性能 | `stat gpu` 增量 ≤ 0.3 ms（一个全屏 pass） |
| 边缘 | 天空/UI 不被误伤（必要时在材质里按 SceneDepth 排除天空） |

---

## Part 4 · 材质变体（细节才决定"像不像平面"）

原则：**不复制母材质做第二套**，而是"母材质 + 一个开关参数"。每类给一个 `_Flat` 实例即可。

### 4.1 地面 `M_GroundTerrain`

| 改什么 | 怎么改 | 目标值 |
|---|---|---|
| 细节法线 | 断开 detail normal 的 `Add` | 消失 |
| 粗糙度 | `Roughness + 0.15`（Clamp） | 更哑光 |
| 颜色 | 接一个 4–6 档 posterize（同 Part 3 的公式） | 大色块 |
| 混合 | 群系混合权重保留 | 不变 |

产出：`MI_GroundTerrain_Flat`。

### 4.2 植被 `M_VegCard_Master`

| 改什么 | 怎么改 |
|---|---|
| 叶片贴图 | 换成 2–3 色渐变（或把原图 posterize 后重导） |
| 风场 | **保留 WPO**（`MPC_Wind` 不动） |
| 法线 | 关掉叶片法线 |
| 远景 | `MI_Impostor_island_tree_01` 降饱和 |

产出：`M_VegCard_Flat` + `MI_VegCard_Flat_*`。验收：风吹还在、叶片无高频噪点。

### 4.3 机器与道具

| 改什么 | 怎么改 |
|---|---|
| 法线细节 | 静态开关 `bFlatDetail=0` 时旁路 |
| 粗糙度 | +0.15，去掉镜面感 |
| AO | 衰减半径收窄、强度抬硬 |
| 颜色 | 母材质加 `FlatTint` 向量，向 0.5 靠 15% |

产出：机器母材质加开关 + 3 台主力机器的 `_Flat` 实例（先小范围验证）。

### 4.4 水面 `MI_Water_Project`

| 改什么 | 怎么改 |
|---|---|
| 高频法线 | 只保留 2 个低频法线 |
| 波光强度 | −30% |
| 泡沫阈值 | 抬高（少泡沫） |
| Fresnel | **保留**（水感全靠它） |

产出：`MI_Water_Project_Flat`。

### 4.5 （可选，进阶）一个 MPC 统一驱动

新建 `MPC_Flat`，一个标量 `FlatAmount`；上面四个变体里都用 `Lerp(正常, 扁平, FlatAmount)`。这样档位切换只要写一个 MPC 值，不用逐个改材质参数。代价是所有母材质都要加这条 Lerp —— 建议**先按 4.1–4.4 手动做通**，再回头统一。

---

## Part 5 · 描边（已有资产，只加参数）

1. 参考 `AFactoryInteractionHighlight` 的 `OutlinePostProcess`（`Source/FactoryGame/Public/FactoryInteractionHighlight.h:59`）
2. 已有 `r.CustomDepth=3`，建筑/机器写 stencil 1
3. 新建 `PP_Outline_Flat`：从 `SceneTexture:CustomStencil` 读 stencil==1 → 做 3×3 邻域差 → 描边
4. 只在 Flat 档生效（同 Part 3 的 `EffectStrength` 机制），宽度 1–2px

验收：轮廓清楚、不闪、不糊满屏；Realistic 档关闭。

---

## Part 6 · 性能核对（别把"省"做成"贵"）

| 项 | 预算 | 超了先砍 |
|---|---|---|
| Flat 稳态 vs 写实 | **≤ 0**（同 pass graph） | 后处理 pass → 描边 → LUT |
| 切档瞬间 | `apply` < 1 ms | 已优化，不应超标 |
| 全屏后处理 | ≤ 0.3 ms @1080p | 降到半分辨率采样 |

测法：

```text
stat gpu            # 两档各记一组，比 Total
stat unit           # 看 Frame/Game/GPU
world.look preset flat     # 看日志里的 apply ms
```

1000 机器场景跑一遍，结论写进报告（**没有数字的优化等于没做**）。

---

## Part 7 · 出图与归档

1. 三个固定机位（近景机器 / 中景工厂 / 远景地形）各拍两档 = 6 张
2. PT 图：切 Path Tracer 视图模式，低分辨率先出，确认无穿帮再升
3. 拼 2×3 对比图，标注 5 条规格（色阶/细节/阴影/轮廓/骨架）
4. 写 `game/阶段/TA-W0-平面化渲染 完成报告.md`：规格、改动点、性能数字、对比图

---

## 附录 A · 命令速查

| 命令 | 作用 |
|---|---|
| `world.look` | 打印当前观感 + 档位 |
| `world.look preset flat` | 切平面化 |
| `world.look preset realistic` | 切回写实 |
| `world.look sat 0.9` | 单独调饱和度（走全量重刷） |
| `world.look bloom 0.5` | 单独调 Bloom |
| `world.atmos` | 云/雾/天空/LUT 状态 |
| `world.look gi 2` | 光照档位（关/Lumen/RTGI） |

## 附录 B · 参数速查

| 参数 | 写实 | Flat | 作用 |
|---|---|---|---|
| `FlatColorSaturation` | 1.12 | 0.82 | 降饱和 |
| `FlatColorContrast` | 1.08 | 1.14 | 提对比 |
| `FlatBloomIntensity` | 0.9 | 0.55 | 压光晕 |
| `FlatAOIntensity` | 0.95 | 0.70 | 减弱接触阴影 |
| `FlatFogDensityScale` | 1.0 | 1.15 | 雾略浓 |

## 附录 C · 排错表

| 现象 | 原因 | 处理 |
|---|---|---|
| `world.look preset` 不认识 | 编辑器没重启，还是旧 DLL | 重启编辑器 / Ctrl+Alt+F11 |
| Flat 档画面没变化 | 只改了参数，LUT/后处理还没建 | 先导入 LUT，再建 PP_Flat |
| 切回写实后颜色变淡 | LUT 被设成了 identity | 确认 `T_LUT_E3_Flat` 存在性检查生效；`world.look preset realistic` 会还原 |
| 后处理让画面变灰 | Blendable Location 设成了 Before Tonemapping | 改回 After Tonemapping |
| 材质编译报错 | Custom 节点输出类型不对 | 用 `CMOT Float 3` |
| 描边把天空也描了 | 没按 stencil/深度过滤 | 只取 stencil==1 |

## 附录 D · 文件清单

```text
新增（已入库）
  Tools/art/make_flat_lut.py                       LUT 生成器
  build/e3/LUT_Flat_33.cube                        33³ cube（构建产物）
  ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png           256×16 条带图（导入用）
  docs/assets/TA-W0/lut_preview.png                前后对比
  docs/教程-Flat平面化环境渲染.md                    本文

改动（已编译通过）
  Source/FactoryGame/Public/FactorySceneLighting.h        枚举 / 属性 / 快照 / PP_Flat MID
  Source/FactoryGame/Private/FactorySceneLighting.cpp     开关 / LUT 接管 / 后处理挂接 / 计时

待建（编辑器里手工）
  Content/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat      (导入 PNG)
  Content/Environment/PostProcess/PP_Flat                        (Post Process 材质)
  MI_GroundTerrain_Flat / M_VegCard_Flat / MI_Water_Project_Flat (材质变体)
```

---

*编译验证：`Build.bat WorldEditor Win64 Development -LiveCoding` → `Result: Succeeded`。*
