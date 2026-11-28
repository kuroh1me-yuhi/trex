# SG1 随机星系生成 · 完成报告

## 0. 需求（原文）

> 用户原话（2026-11-22）：「继续项目构筑，开始太空开发，来一个随机星系生成」。

解读：太空开发的第一块地基 = 一个**随机星图生成器**。本阶段交付纯 C++ 的确定性星系生成核心（引擎无关，放在
`Source/FactoryGame/Core/Space/`），用 ctest 验证；UE 接入（控制台命令、2D 星图 HUD、存档存种子）**不在本阶段**，
留作后续阶段。

约束（来自 `game/14 太空扩展.md` 第 11 节、`game/20 太空 Phase 2 设计.md`、`README.md`、`game/12` §1 第 7 条）：

- Core 不 include 任何 UE 头；全部整数，无 `float`/`double`；不用 `<random>`；同种子同结果。
- 随机数复用 `FactorySim/Core/Sim/Random.h`，不另起一套。
- 冻结线：不改 `Data/*.json`、`Data/schema`、`SimSubsystem`、`FactoryMenuWidget`。
- 不 `git add -A`，只新增文件，不提交（除非用户要求）。

## 1. 复用优先：搜过什么 / 为什么不用 / 自研成本（game/18 §4）

### 1.1 仓库内复用（先找现成的）

| 现成能力 | 位置 | 用法 |
|---|---|---|
| SplitMix64 随机源（状态可存档、`Range` 闭区间、`ChancePercent`） | `Source/FactorySim/Core/Sim/Random.h` | 星图主随机流；种子 = `Hash64(Seed, GalaxySeedSalt)` |
| `Hash64` / `HashCombine64` 混合函数 | 同上 | 派生种子；校验和逐字段混合 |
| 「同种子同星图」约定、FNV 风格校验和 | `Core/Space/SpaceScan.{h,cpp}`（S23） | 约定与校验和风格对齐 |
| 字符串物品 Key（与 `Data/items.json` 的 id 一致） | `Data/items.json` | 资源用字符串 Key，**不** include S1 数据表（保持 Core 无依赖） |
| `TEST` / `CHECK` / `REQUIRE` 测试框架 | `Tools/simtests/tests/TestMain.h` | 新增 `space_galaxy_test.cpp`，风格与 `space_s23_test.cpp` 一致 |

### 1.2 外部搜过什么（2026-11-22，`web_search` 两组查询）

查询：「deterministic procedural galaxy generation algorithm star systems lanes C++ open source」、「procedural galaxy map generator open source library starmap lanes Prim minimum spanning tree」。

| 来源 | 类型 / 许可 | 看了什么 | 为什么不直接用 |
|---|---|---|---|
| [sturnclaw/pioneer `StarSystemGenerator.cpp`](https://github.com/sturnclaw/pioneer/blob/9761f822de3b3d8067625f2257c960b9b45efb03/src/galaxy/StarSystemGenerator.cpp) | 开源游戏（GPL 系）C++ | 「同 seed 同系统」的派生方式：每个系统用固定盐 + 坐标 + 宇宙种子生成独立 `Random` | 依赖其自有 `fixed` 定点类型与 `SystemBody` 数据模型，耦合重；**GPL 代码不拷入本项目**（本项目许可证未核对）。只借鉴「按 seed 派生独立随机流」的思路 |
| [FreeOrion `universe/Universe.cpp`](https://raw.githubusercontent.com/freeorion/freeorion/0b70f89c6055be90bb20f53d71e19663fdfff628/universe/Universe.cpp) | 开源 4X（GPL 系） | 最小间距拒绝采样（`MIN_SYSTEM_SEPARATION`、最近邻距离）、环形/中心分布 | 用 `double` 与 `<random>`（`DoubleDist`、`GaussianDist`），**违反本项目「全整数、不用 `<random>`」规则**。只借鉴「拒绝采样 + 最小间距」的思路 |
| [Zeracles「Starmap / Minimal Spanning Tree」](https://wiki.uqm.stack.nl/script/index.php?title=User:Zeracles/Starmap/Minimal_Spanning_Tree&oldid=23893#1) | MATLAB 脚本（wiki，许可未明） | Jarník/Prim 最小生成树保证星图连通 | MATLAB，且作者注明「运行慢、仅 50 点级」。只借鉴 Prim 思路，用整数平方距离自实现（O(N²)，N ≤ 64 足够） |
| [yudhanjaya/Starmap](https://github.com/yudhanjaya/Starmap) | JavaScript，故事向 | 「星系 → 恒星 → 行星」的层级组织 | 语言不符；面向文字叙事，不是可验证的确定性核心 |
| [StarGen（Lindenwood 大学，2026）](https://digitalcommons.lindenwood.edu/game_design/41/#1) | 设计工具（论文型） | 跳跃航线流水线的概念 | 是离线工具而非库，无可嵌入的 C++ 核心 |
| TCD 博士论文（2011，星系分层树与螺旋臂生成） | 学术论文 | 「分层 + 随机补点」的层级思路 | 面向大规模渲染与树状懒生成，超出本阶段需要 |

**结论**：没有一个现成库同时满足 ① 全整数、② 不用 `<random>`、③ 引擎无关可进 `Core/`、④ 算法版本化、同种子跨平台逐位一致。
GPL 来源只作**思路参考**，没有拷贝任何代码、没有引入任何外部资产。

### 1.3 自研成本

- 代码：`SpaceGalaxy.h` 183 行、`SpaceGalaxy.cpp` 870 行、`space_galaxy_test.cpp` 484 行（16 个 `galaxy.*` 用例）。
- 复杂度：放星（拒绝采样 + 最小间距）、Prim MST + 最近邻边、Dijkstra 航线，都是几十行量级的标准算法，自研风险低。
- 维护成本：算法一旦发布不能改（改动会让旧种子星图漂移），必须升 `GalaxyAlgorithmVersion`，已在头文件注释中写明。

## 2. 实现

### 2.1 文件（全部为新增、未提交）

- `Source/FactoryGame/Core/Space/SpaceGalaxy.h` —— 数据结构与公开 API（见 §2.2）。
- `Source/FactoryGame/Core/Space/SpaceGalaxy.cpp` —— 生成流水线实现。
- `Tools/simtests/tests/space_galaxy_test.cpp` —— 16 个用例。
- `game/阶段/SG1 随机星系生成 完成报告.md` —— 本文件。

### 2.2 公开 API

- `GenerateGalaxy(const GalaxyConfig&) -> GalaxyMap`：同配置 → 逐位相同的星图。
- `GalaxyMap::Checksum()`：64 位稳定校验和（按固定字段顺序用 `HashCombine64` 混合）。
- `FindGalaxyRoute(map, from, to) -> GalaxyRoute`：Dijkstra，权重 = `TravelTicks`。
- `IsGalaxyConnected(map)`、`GalaxyLaneTravelTicks(distance)`、`FormatGalaxyText(map, max)`。
- 恒星 / 行星类型的 Key 与恒星输出百分比查询函数。

### 2.3 生成流水线（与代码一一对应）

1. **种子**：`Random Rng(Hash64(Seed, GalaxySeedSalt))`，`GalaxySeedSalt = 0x47414C4158595347`（"GALAXYSG"）。
2. **放星**：圆盘拒绝采样，中心略密（保留概率 `(2R²−D²)/2R²`，边缘约 50%），最小间距 `Sep²` 检查；尝试上限 `Wanted × 400`。
   参数夹紧：系统数 1..64，半径 100..2000，最小间距 10..`Radius/2`，夹紧后的值写回 `GalaxyMap`。
3. **排序**：按 `(R², X, Y)` 排序，`Id` = 下标；`Id 0` 永远是离中心最近的「家」。
4. **恒星**：权重 `{红矮星 60, 橙 22, 黄 10, 白 6, 蓝 2}`；输出百分比 `{40, 70, 100, 130, 160}`；家固定为黄矮星。
5. **行星**：按轨道带 `bucket = min(3, rank×4/count)` 决定类型权重；白/蓝热星在内两带把 15 点岩质让给熔岩。
   野外行星数 `Range(0,3)+Range(0,3)`；家星系固定 4–6 颗，前四颗为：岩质（铁+铜）、岩质（钛+铁）、岩质（石）、气态（氦-3）。
6. **矿体**：岩质 0/1/2 个矿（30%/65%/其余）；熔岩 1–2；冰 1–2（水、氦-3）；气态仅氦-3。丰度 `Range(1, 上限)`；同一天体不重复矿种。
7. **小行星带**：35% 一条，其中 15% 再加一条；家的带固定为钛 2 + 稀有矿 1。
8. **航线**：Prim 最小生成树（按整数平方距离）保证连通，再给每个系统连最近两个邻居；
   `Distance = ISqrt64(d²)`（Newton 整数开方）；`TravelTicks = max(600, Distance×10)` 截断到 `uint16`。
9. **名字**：12 个前缀 × 10 个后缀 + `-` + 三位编号（`Id+1`），同图内唯一。

## 3. 验证

### 3.1 构建与测试

- 独立构建目录 `build/galaxy-sim`（未动已有的 `build/simtests`）：
  `cmake -S Tools/simtests -B build/galaxy-sim -G Ninja` → `cmake --build build/galaxy-sim` → `ctest`。
- MinGW g++ 16.2，`-Wall -Wextra -Wpedantic`：**新增三个文件零警告**（构建日志中仅已有文件有警告，与本阶段无关）。
- 全量：`core_tests` 183 个用例，最终 **全部通过**（`ctest --test-dir build/galaxy-sim`：100% passed）。
- 调试过程中唯一一次失败是黄金值占位（`GoldenChecksumV1Seed42` 先写 0，运行得到 `237199509136605654` 后写入）。
- `SpaceGalaxy.cpp` 补充了 `#include <utility>`（使用了 `std::move`）。

### 3.2 16 个用例覆盖

| 用例 | 验证内容 |
|---|---|
| `galaxy.same_seed_same_map` | 6 个种子，同种子两次生成的校验和与文本完全一致 |
| `galaxy.seed_changes_map` | 不同种子校验和不同，坐标确有差异 |
| `galaxy.golden_checksum_v1` | seed 42 默认配置的黄金值 `237199509136605654`（回归锁） |
| `galaxy.checksum_sensitive_to_fields` | 改坐标 / 名字 / 航程 / 天体档位，校验和都会变 |
| `galaxy.system_count_clamped` | 0 与 −5 → 1 个；1000 → 64 个 |
| `galaxy.positions_in_disc_and_spaced` | 全部在圆盘内、两两间距 ≥ 最小间距、按距中心排序 |
| `galaxy.home_is_centre_nearest_and_starter` | 家 = Id 0、黄矮星、离中心最近；铁、钛、氦-3 齐全；有小行星带 |
| `galaxy.bodies_well_formed` | Rank 连续、档位 1..4、气态为 3..4 且只含氦-3、矿种在白名单内、丰度 1..5、同天体矿种不重复 |
| `galaxy.lanes_connected_unique_and_timed` | 连通；A<B；无重复边；`Distance` 是平方距离的整数平方根；航程公式；每个系统度数 ≥ 2 |
| `galaxy.routes_follow_lanes` | 家到所有系统的最短路：路径沿真实航线，逐段航程之和 = 报告值；自环 0 tick；非法 Id 不可达；正反向代价相等 |
| `galaxy.connectivity_detects_break` | 清空航线后判定为不连通、路由不可达；单系统连通 |
| `galaxy.star_distribution_bias` | 24 张图、不含家的约 1400 个样本：蓝星 < 6%，红矮星 > 45%；输出百分比 100/40/160 |
| `galaxy.names_unique_and_formatted` | 同图名字唯一；格式「音节-三位编号」，编号 = `Id+1` |
| `galaxy.lane_travel_ticks` | 航程下限 600、60 → 600、61 → 610、100 → 1000 |
| `galaxy.config_clamps_reported` | R50 → 100；R5000 → 2000、间距 5000 → 1000；间距 1 → 10；夹紧值写回 `GalaxyMap` |
| `galaxy.text_summary_has_home` | 文本含 `GALAXY seed=42`、`[HOME]`、`star=yellow`；行数限制生效；同输入输出同文本 |

### 3.3 样本抽查（`build/galaxy-sim/galaxy_dump.exe 42 24`，临时诊断工具，不入库）

- seed 42、24 系统：33 条航线，航程 min 710 / max 4040 tick；家到最远系统 4 跳、6950 tick。
- seed 1234、64 系统：82 条航线，航程 min 620 / max 2230；连通。
- 家星系输出：`Synur-001 [HOME] star=yellow`，行星 p0 铁×3+铜×2、p1 钛×2+铁×2、p2 石×3、p3 氦-3×3、p4 冰（水+氦-3）、p5 气态；小行星带钛+稀有矿。
- 一些行星无矿（岩质 `-`，约 30%），属于设计预期。

## 4. 未完成 / 已知边界

1. **存档字段未做**：星图没有进存档。设计不变（存「种子 + 参数 + `GalaxyAlgorithmVersion`」，读档重生成），待需要持久化玩家改动时再做。UE 接入已在第 6 节完成。
2. **MSVC `/W4` 未验证**：本机 `cl.exe` 不在 PATH。UE 构建（第 6 节）用的是 UE 自带的 MSVC 工具链编译了 `Core/Space/SpaceGalaxy.cpp`，构建日志中无 `warning C` 行，但 `/W4` 的专项核对仍建议做一次。
3. **UE 构建**：已运行（第 6 节），`WorldEditor Win64 Development` 通过。
4. **星图预览图未生成**：文本摘要（`FormatGalaxyText`）已覆盖验收需求；如需图形预览，后续用 SVG/PPM 或随 HUD 阶段一起做。
5. **`game/12` 阶段表未更新**：按 S40f 惯例应在 `game/12` §5 登记阶段，本次未改（该文件有他人未提交改动，避免冲突）。
6. **未提交**：新增三个文件为 untracked。仓库中已有的其他修改（`Tools/simtests/tests/poi_s16_test.cpp` 等）不是本阶段产生，未触碰。

## 5. 文件清单

- 新增：`Source/FactoryGame/Core/Space/SpaceGalaxy.h`（183 行）
- 新增：`Source/FactoryGame/Core/Space/SpaceGalaxy.cpp`（870 行）
- 新增：`Tools/simtests/tests/space_galaxy_test.cpp`（484 行，16 用例）
- 新增：`game/阶段/SG1 随机星系生成 完成报告.md`（本文件）
- 新增（UE 接线）：`Source/FactoryGame/Public/FactoryGalaxyCommands.h`（世界子系统 `UFactoryGalaxySubsystem`）
- 新增（UE 接线）：`Source/FactoryGame/Private/FactoryGalaxyCommands.cpp`（`world.galaxy` 命令）
- 新增（UE 接线）：`Source/FactoryGame/Public/FactoryGalaxyMapWidget.h`、`Source/FactoryGame/Private/FactoryGalaxyMapWidget.cpp`（星图 HUD，纯 Slate 自绘）
- 构建产物：`build/galaxy-sim/`、`build/sg1/`、`build/ue-build-sg1.log`（已被忽略，不入库）
- 截图产物：`Saved/Screenshots/SG1/SG1_galaxy_map.png`、`SG1_galaxy_route.png`（`Saved/` 已被忽略）

## 6. UE 接线（world.galaxy 命令 + 星图 HUD）

### 6.1 做了什么

- **控制台命令** `world.galaxy`：
  - `world.galaxy` / `world.galaxy map`：打开星图（没有星图时用默认 seed 1、24 星系）；
  - `world.galaxy gen <seed> [count]`：生成并打开；
  - `world.galaxy close`：关闭，还原主 HUD 与输入模式（与 `world.orbit` 同一口径）；
  - `world.galaxy log [n]`：把 `FormatGalaxyText` 逐行打到 `LogWorldGalaxy`；
  - `world.galaxy route <from> <to>`：日志打印最短航线（跳数、tick、路径）；星图开着且 from 为家时同步高亮；
  - `world.galaxy check`：固定三组参数（42/24、1234/64、7/1）自检：同参数两次生成校验和一致、连通、家为 0、航线 `A<B` 且航程 ≥ 600 tick；
  - `world.galaxy shot [name] [AutoQuit=1]`：打开星图，约 1.5 s 后截图到 `Saved/Screenshots/SG1/<name>.png`。
- **状态**：`UFactoryGalaxySubsystem`（`UWorldSubsystem`，每个 World 一份），只保存当前 `GalaxyConfig` / `GalaxyMap` 与星图 HUD 指针（`UPROPERTY`，防 GC）。不改 `SimSubsystem`、不改存档、不改 `Data/*.json`。
- **HUD**：`UFactoryGalaxyMapWidget`，纯 Slate 自绘（和 `UFactoryOrbitHUDWidget` 同一套写法）。左：星图圆盘、全部航线、星系点（按恒星类型上色，家为金环，所选为白环，家→所选路线为金线）、星系名、图例；右：所选星系详情（恒星、输出百分比、坐标、邻接航线、行星、矿体、小行星带）与「家 → 所选」路线摘要（跳数 · tick · 约几秒）。鼠标左键点星系选中，命中半径 14 px。

### 6.2 验证

- **UE 构建**：`Build.bat WorldEditor Win64 Development -Project=E:\gameset\World.uproject -WaitMutex -NoUBA`，日志 `build/ue-build-sg1.log`，`Result: Succeeded`，无 `warning C` 行。
  - 第一次构建失败（退出码 6）：`FactoryGalaxyMapWidget.h(62)` / `FactoryGalaxyCommands.h(45)` 报 `Expected a GENERATED_BODY() at the start of the class`。原因：写文件时缩进被写成了字面量 `\t` 两个字符，UHT 认不出 `GENERATED_BODY()`。已用 `sed` 把 4 个新文件里的字面 `\t` 替换为真正的制表符，之后构建通过。
- **headless 自检**：`UnrealEditor-Cmd.exe World.uproject -unattended -nullrhi -ExecCmds="world.galaxy check, world.galaxy log 6, quit"`。三组 `[GALAXY][CHECK]` 全部 PASS（`0 failed of 3`）。seed 42 / 24 的校验和 `034ab3b262fc01d6`，与 Core 的 `GoldenChecksumV1Seed42`（十进制 237199509136605654）一致。
  - **注意**：`quit` 在 `-ExecCmds` 里没有让 `UnrealEditor-Cmd` 退出，进程挂到 `timeout 600` 才被杀（退出码 124）。日志已经全部写完；以后 headless 验证要么加 `timeout`，要么在命令里显式退出（参考 `world.s23accept` 的 `RequestExitWithStatus` 写法）。
- **截图验收（`-game -RenderOffscreen -ResX=1920 -ResY=1080`）**：
  - `world.galaxy gen 42 24, world.galaxy shot SG1_galaxy_map 1` → `Saved/Screenshots/SG1/SG1_galaxy_map.png`（1920×1080）：标题、地图、右侧详情、图例都正常显示，自动退出正常。
  - `world.galaxy gen 42 24, world.galaxy route 0 9, world.galaxy shot SG1_galaxy_route 1` → `SG1_galaxy_route.png`：`[GALAXY][ROUTE] 0 -> 9 found=1 hops=6 ticks=8810 path=#0 -> #1 -> #2 -> #7 -> #4 -> #5 -> #9`，图中金线与日志路径一致，右侧摘要「家 → 所选：6 跳 · 8810 tick（约 881 秒）」。

### 6.3 已知边界（UE 侧）

1. 星系名字较密时会互相压字（图中 `Koror-011` / `Venos-013`、`Qorith-004` / `Synax-009`）。这是纯 Slate 文本，没有做避让，后续可加标签避让或只在放大后显示名字。
2. 星图状态只在当前 World 内有效，切地图或重启即丢失；这与「存档不存星图」的设计一致。
3. 矿体显示的是 Key（如 `iron_ore*3`），还没有接 `FactoryUI::ItemName` 的中文名（那需要 item id，而 Core 只用字符串 Key）。
4. 没有键位绑定（M/Esc 关闭）：关闭只走命令 `world.galaxy close`，以免抢占主 HUD 的键位。
5. `/W4` 专项核对仍未做（见第 4 节第 2 条）。

## 7. v2：现实天体（星云 / 黑洞 / 白矮星 / 中子星 / 棕矮星）

说明：第 2、3 节的数字是 v1 时的。本节之后以 v2 为准。

### 7.1 为什么改

- 用户要求（m00340，原话）：「加上星云，黑洞，白矮星等现实天体」。
- v1 只有 5 类恒星，没有遗迹和星云。v1 没有对外发布，所以直接把算法版本提到 2，不做迁移。

### 7.2 算法变化（`GalaxyAlgorithmVersion` 1 → 2）

- 恒星类扩到 9 类：RedDwarf / Orange / Yellow / White / Blue，加上 BrownDwarf（棕矮星）、WhiteDwarf（白矮星）、NeutronStar（中子星）、BlackHole（黑洞）。
- 权重改为千分比 `{560,190,100,50,20,40,25,10,5}`；输出百分比 `{40,70,100,130,160,5,15,0,0}`。
- 遗迹配额：系统数 ≥ 8 必有白矮星，≥ 16 必有中子星，≥ 24 必有黑洞。这些位置在逐星循环之前抽取，所以默认 24 星系的星图三类必定出现。原因：0.5% 到 2.5% 的稀有类在典型星图里会缺席。
- 天体规则：
  - 黑洞：0 颗行星，1 条吸积盘带（`rare_ore` 60/4、`antimatter` 40/2，1 到 2 个矿体）。
  - 白矮星：0 到 2 颗岩质行星，必有 1 条碎屑带。
  - 中子星：0 到 1 颗（岩质 60 / 冰 40），无带。
  - 棕矮星：0 到 2 颗（冰 70 / 气态 30）。
  - 普通恒星不变。
- 星云：4 类 `GalaxyNebulaKind` {Emission 发射 / Planetary 行星状 / SupernovaRemnant 超新星遗迹 / Dark 暗星云}，权重 {35,25,15,25}，基础半径 {70,25,40,110}。
- 挂靠规则：
  - 发射星云挂在蓝星或白星上。
  - 行星状星云挂在白矮星上。
  - 超新星遗迹挂在中子星或黑洞上。
  - 暗星云不挂靠。
  - 每个系统最多挂一团，家星系不挂。
  - 没有宿主时，行星状和超新星回落为暗星云；发射星云自由漂浮，位置在圆盘 90% 半径以内，最多试 64 次，失败回落到原点。
- 半径 = 基础半径 + 密度 × 6 + Range(0,15)，密度 1 到 3。
- 星云矿：发射星云 `helium3`（丰度 = 密度 + 1）；行星状 `helium3` 1 到 2；超新星 `rare_ore` 1 到 3；暗星云 `stone` 1 到 2。
- 星云名字：前缀 {Ash, Lume, Hyra, Sable, Veil, Opal, Cind} + "-N" + 两位编号。
- 配置：`GalaxyConfig.NebulaCount = 3`，夹到 0..8（`GalaxyMaxNebulae`）。`GalaxyMap` 新增 `Nebulae`，校验和混入星云字段。`FormatGalaxyText` 头部加 `nebulae=N`，每团星云一行 `NEBULA ...`。

### 7.3 测试

- Core：189 个用例全部通过（`./core_tests.exe`，日志 `build/galaxy-sim/run-v2b.txt`）。
- 新增用例：`galaxy.remnant_quota_and_bodies`、`galaxy.nebulae_hosts_and_placement`、`galaxy.nebula_count_clamped`。黄金值改为 `galaxy.golden_checksum_v2`。
- 黄金值 seed 42 / 24 systems：`6626210299716199673`，十六进制 `5bf50729119e64f9`。

### 7.4 UE 侧

- 颜色与标签：棕矮星、白矮星、中子星、黑洞各有颜色与中文名。
- 星图标记：黑洞是深色本体 + 橙色吸积盘环；白矮星有冷白光晕；中子星画十字（脉冲束）。
- 星云：4 层半透明同心圆，画在最底层，名字挂在云的上缘。
- 图例：一行，恒星 9 类 + 星云 4 类。
- 详情面板：遗迹有一句话说明（`StarNote`）；挂靠的星云有一行「星云 名（类型）· 密度 · 矿*丰度」；天体行是「N 颗行星 · M 条带」，黑洞的吸积盘计入带。
- `world.galaxy check`：新增星云数和遗迹配额检查，3/3 PASS。seed 42 的 UE 校验和 `5bf50729119e64f9` 与 Core 一致。
- 截图（1920×1080，`-game -RenderOffscreen`）：
  - [SG1_galaxy_v2_map.png](Saved/Screenshots/SG1/SG1_galaxy_v2_map.png)：全图。
  - [SG1_galaxy_v2_bh.png](Saved/Screenshots/SG1/SG1_galaxy_v2_bh.png)：路线 0→3，红矮星 Ryeth-004。
  - [SG1_galaxy_v2_hole.png](Saved/Screenshots/SG1/SG1_galaxy_v2_hole.png)：路线 0→2，黑洞 Dunith-003。详情显示黑洞说明，挂靠超新星遗迹 Cind-N02（密度 2，`rare_ore*3`），吸积盘带 `rare_ore*4`。

### 7.5 已知边界与未做

- 同 v1：Ithil-011/Qoron-013、Ryeth-004/Ryara-009 等标签仍有重叠。
- 黑洞在深色背景上只有色块加橙环，图例的黑洞色块偏暗，可改成纯环。
- 存档仍不存星图（种子已足够，待后续）。
- `/W4` 仍未用 cl 验证。
- game/12 阶段表仍未登记 SG1（该文件有他人未提交改动，未动）。
