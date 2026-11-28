# S27 UI 科幻实用主义 · 完成报告

> 阶段：S27（UI 科幻实用主义负责人）
> 日期：2026-11-18
> 范围：HUD 去复杂元素/去键位长文、F1 键位帮助浮层、设置→控制页键位网格、共用「科幻框」控件与视觉 token、主菜单/暂停/设置/背包/科技树一致性、`world.selfcheck` HUD 项、验收命令与截图
> 结论：**极简 HUD + 键位集中到 F1/设置 + 1 px 科幻框** 已落地；构建 Succeeded、`world.s27test` **12/12 PASS**、selfcheck **10/10（commandlet + 游戏内）**、S5/S7/S8/S18/S19/S25 不退化。**ctest 与 S14 的 5 个失败全部来自并行 S26 地形/存档 v3 窗口的未完成改动**（失败项均为 worldgen/存档迁移/physics 站立高度，UI 项 0 失败），详见 §2.5/§3.1；S27 自身没有改 Core/Sim/存档/地形生成。

---

## 0. 结论先行

| 验收项 | 结果 | 证据 |
|---|---|---|
| UE 构建 | **Result: Succeeded**（`EXIT=0`） | `build/ue-build-ui2.log`（§2.1） |
| `world.s27test` | **PASS (12 checks)** | `build/s27-test.log`（§2.2） |
| 去键位长文 | PASS（HUD `GetControlsLine` 恒空；目标卡不再有 WASD 段） | `[S27][TEST] CHECK no_key_text=PASS` |
| 目标一行 + F2 折叠 | PASS | `goal_one_line` / `goal_fold` |
| 建造提示仅建造模式 | PASS（进入/离开建造相机各验一次） | `build_hint_gated` |
| 1 px 准心 | PASS（`minExtent=1.00`） | `crosshair_1px` |
| F1 帮助 5 组 21 行、可开关 | PASS（GameAndUI/cursor、快捷栏收起） | `help_rows` / `help_toggle` |
| 设置→控制页同表 | PASS（移动/建造/交互/界面/存档 + F1/F2） | `settings_controls_keys` |
| 截图 | **4 张 1920×1080**（极简 HUD / F1 帮助 / 设置-控制 / 建造模式 HUD） | `game/阶段/assets/S27/`（§2.3） |
| 改前/改后对比 | 2 张（并排 + 顶部裁剪），同图同出生点 | `S27_compare_before_after.png` / `S27_compare_hud_top.png` |
| `world.selfcheck` | **10/10 PASS**（commandlet exit 0；游戏内同样 10/10） | §2.4 |
| S5/S7/S8/S14/S18/S19/S25 | S5 25/25、S7 65/65+1 note & `-game` 67/67、S8 57/57+1 note & `-game` 61/61、S18 23/23、S19 17/17、S25 13/13；**S14 15/16（stand_no_sink，来自并行地形 v3）** | §2.6 |
| ctest | **未绿**：旧组合 144/148（4 项 worldgen/迁移），并行窗口重编后 152/159（7 项全为 S26 地形）+ 120 s 超时；UI 项 0 失败 | §2.5 |

![极简 HUD](assets/S27/S27_hud.png)

![F1 键位帮助](assets/S27/S27_help.png)

![设置-控制页](assets/S27/S27_controls.png)

![建造模式 HUD](assets/S27/S27_hud_build.png)

![改前改后对比](assets/S27/S27_compare_before_after.png)

---

## 1. 做了什么

### 1.1 去掉复杂元素与键位长文（HUD）

HUD 从「四块大卡 + 两段键位长文」变成「一条状态带 + 一行目标 + 一条 toast + 建造提示 + 快捷栏」：

| 位置 | 改前（S25） | 改后（S27） |
|---|---|---|
| 左上 | 「工厂状态」标题 + 电力/生命/护盾/敌人/统计 7 行 | 10 px 标题 + **电力 / 生命 / 威胁 一行**（定宽字段）+ 一行极淡 Tick/机器/管道/流量/电网诊断 + 仅异常时出现的琥珀警告行 |
| 右上 | 「目标」大字 + 下一解锁 2 行 + 「新手引导 1/4」+ 引导步骤 + **3 行 WASD/V/1–0/N/Tab/F5 键位长文** | **一行小字「目标 · 下一解锁 · X（10 点）」** + 一行极淡「引导 1/4 · 进入俯视建造视角」（不带键位）；**F2 收起/展开** |
| 顶部 | 「场景就绪：按 V 进入建造视角，N 打开科技树，G 查看机器」长 toast | `场景就绪`（一行；`FactoryUI::LocalizeToast` 映射） |
| 中央欢迎卡 | 900 px 宽大卡 + 场景介绍 + 3 行键位 + “先按 N” | 删除大卡；场景摘要收成状态带里一行小字（6 秒后折叠），**无键位** |
| 准心 | 2 px 线 + 1 px 黑底 + 4 px 中心点 | **1 px 线 + 1 px 黑底偏移 + 1 px 中心点**（`GetCrosshairMinExtent()==1.0`） |
| 命中提示 | 760 px 卡片 + 居中 17 px 文本 | **准心下方一行 12 px 短文本，无卡片底**（名称 · 动作） |
| 左下建造提示 | 常驻（游戏态也显示） | **仅建造相机/拆除模式显示**；离开后 Collapsed |
| 右下建造栏 | 常驻 23 项 | **仅建造模式显示**；游戏态隐藏但控件仍构建（S11/selfcheck 计数不退化） |
| 快捷栏 | 10 格 108×46、2 px 底 | 10 格 **100×40、1 px 细框**；选中格青色框 + 青字，空格暗线 |

- 交互提示里的键位也一并去掉：`NewHint` 从「左键 / E 打开机器面板」「Q 拆除模式可拆」改成「打开机器面板」「可拆除」等动作描述；`GetBuildStatusTextCN/GetGhostStatusTextCN/GetMachineHintTextCN` 不再含 `按 V/1–0/Q/G/Esc`。
- 英文内部行 getter（S7/S8 自测依赖的 `GetBuildLine/GetGhostLine/GetTechLine/GetCombatLine/GetShieldLine/GetWarningLine/GetToastLine`）与 S18/S21 的 `GetInteractionLine` **保留**，只是显示层换皮。
- `hasLegacyKeyText` 恒 false（`LastControlsLine` 不再赋值），作为 selfcheck 的反向校验。

### 1.2 键位唯一数据源：`FactoryKeys`

`Source/FactoryGame/Public/FactoryKeybinds.h` / `Private/FactoryKeybinds.cpp`：

- 5 组 **21 行**：移动 4、建造 6、交互 2、界面 7、存档 2；
- 包含本轮新增的 **F1 键位帮助**、**F2 收起/展开目标**；
- F1 帮助浮层、设置→控制页、`world.s27test/s27shot` 日志全部读这一份表（`GetGroups/GetTotalRowCount/FormatSummary/FormatFlatLine`），不再各写一份长文。

### 1.3 F1 键位帮助浮层（新页面）

`Source/FactoryGame/Public/FactoryHelpWidget.h` / `Private/FactoryHelpWidget.cpp`：

- 全屏压暗底 + 居中 1720 px 科幻框；**5 列网格**（移动/建造/交互/界面/存档），每行是 1 px 线框「键帽」+ 动作；
- 标题 `键位 · CONTROLS`，副标题说明“游戏内 F1 打开/关闭、Esc 或点击任意处关闭、设置→控制页是同一份表”；
- 关闭路径：**F1 再按一次 / Esc / 点击任意处**（`NativeOnMouseButtonDown → PC->CloseHelp()`）；
- 由 `AFactoryPlayerController` 创建并 `AddToViewport(20)`（高于暂停菜单 10），所以：
  - 游戏内 F1 直接打开；
  - 暂停菜单/主菜单新增「键位帮助」按钮也从同一入口打开，帮助浮层可盖在暂停菜单上；
- `IsHelpOpen()` 参与 `SyncInputMode`（GameAndUI + 光标、准心隐藏）和 HUD `IsAnyOverlayOpen()`（快捷栏/建造提示收起）。

### 1.4 设置 → 控制页（S22 分类保留，键位改成同表网格）

- 「控制」页保留鼠标灵敏度/视角平滑/反转 Y 三行（S22/S19 的滑条与保存语义未动）；
- 下方键位从两列 6 行硬编码长文改成 **4 列分组网格**（列宽 326 px、1 px 键帽、12/11 px 字号），与 F1 帮助同一份 `FactoryKeys`；
- 页脚写明“F1 在游戏内打开同一份键位表；本页只读（本轮不做改键）”；
- `GetKeyListSummary()` 改为 `FactoryKeys::FormatFlatLine()`（S22 日志仍可用）。

### 1.5 共用「科幻框」控件（复用优先）

`Source/FactoryGame/Public/FactorySciFiFrame.h` / `Private/FactorySciFiFrame.cpp`：

- `UFactorySciFiFrame`（UMG 小部件）一处实现：深色半透明底 + **1 px 细线框**（`FactoryUI::FrameLineThickness`）+ **4 角 L 形 1 px 角标** + 可选标题 + 内容 `UVerticalBox`；
- 所有 HUD 块（状态/目标/toast/建造提示/建造栏）都用它创建，不再逐块手写 Border；
- 设置面板、背包、科技树这类保留原布局的面板复用静态函数 `AddCornerMarksAtRect / AddCornerMarksToCanvas` 加同一套角标；
- 关键实现细节：根节点用 **SizeBox → Overlay（不是 CanvasPanel）**，角标单独一层 Canvas；否则 CanvasPanel 的 desired size 为 0，底对齐槽会把卡片摆到屏幕外（S27 首轮截图发现并修掉）；
- `Create(Outer, ...)` 用 `NewObject + Initialize`（Outer=宿主 widget），并在无 PlayerContext 的 `-run=SelfCheck` 世界补一次 `BuildFrame()`，所以无头预检也能建出真实控件（selfcheck 的 `buildPalette=24` 靠这条）。

`FactoryUITheme` 新增 S27 token（深色半透明/细线/格子/交替行、字号层级 Micro10/Small12/Body14/Title16/Header20、`PadNumber/PadPercent` 定宽数字字段）。

### 1.6 一致性（主菜单/暂停/设置/背包/科技树）

只统一风格 token，不重做布局：

- **主菜单/暂停菜单**：按钮从实心色块改成「1 px 边框（暗/悬停/选中）+ 深色底」，字号不变；新增“键位帮助”按钮；去掉正文里的 ESC/F5/F9 键位说明（改为“关闭菜单即进入游戏”“键位帮助里查看快速存档”）；
- **设置页**：面板底改 1 px 细框 + `ColorPanelFillSolid` + 四角标记；分类标签沿用 S22；
- **背包（S25）**：1.5 px 边框 → 1 px；配色改 token；面板四角加标记；底部提示不再列 Tab/Shift/Ctrl（改为“暂停菜单可看键位帮助”）；
- **科技树**：根面板改 `ColorPanelFillSolid` + 四角标记；节点卡外框 padding 0 → 1 px（三态颜色逻辑不变）；
- **机器面板**：底部提示不再列 E/F/G/Esc；
- 字号层级：HUD 10/12 为主，面板标题 16-20，正文 14-16；没有新增字体资产。

### 1.7 新增验收命令

`Source/FactoryGame/Private/FactoryS27Commands.cpp`：

| 命令 | 作用 |
|---|---|
| `world.s27test [AutoQuit]` | 真实 `-game` 世界驱动同一批 UI 入口：状态一行/目标一行/无键位长文/10 格快捷栏/建造提示门控/1 px 准心/单行命中提示/帮助 21 行/F1 开关与输入模式/F2 目标折叠/设置-控制同表/场景摘要一行 |
| `world.s27shot [AutoQuit]` | 4 张 1920×1080：`S27_hud`、`S27_help`、`S27_controls`、`S27_hud_build`（额外建造模式证据） |
| `world.s27ui` | 打印当前 HUD/帮助/建造状态（手测/日志） |

### 1.8 交付文件

```text
Source/FactoryGame/Public/FactorySciFiFrame.h / Private/FactorySciFiFrame.cpp     # 共用科幻框（1 px 边框 + 角标 + 内容）
Source/FactoryGame/Public/FactoryHelpWidget.h / Private/FactoryHelpWidget.cpp     # F1 帮助浮层（5 组 21 行）
Source/FactoryGame/Public/FactoryKeybinds.h / Private/FactoryKeybinds.cpp         # 键位唯一数据源
Source/FactoryGame/Private/FactoryS27Commands.cpp                                 # world.s27test / s27shot / s27ui
Source/FactoryGame/Public/FactoryHUDWidget.h / Private/FactoryHUDWidget.cpp       # HUD 极简重排（去键位/去重复块）
Source/FactoryGame/Private/FactoryUITheme.cpp / Public/FactoryUITheme.h           # S27 token + 单行目标 + 定宽数字 + 文案去键位
Source/FactoryGame/Private/FactoryMenuWidget.cpp / Public/FactoryMenuWidget.h     # 按钮细框、帮助入口、控制页键位网格、面板角标
Source/FactoryGame/Private/FactoryPlayerController.cpp / Public/...h              # F1/F2 绑定、帮助浮层创建/输入模式/Esc、交互/建造文案去键位
Source/FactoryGame/Private/FactoryInventoryWidget.cpp                             # 1 px 边框 + 角标 + token + 提示去键位
Source/FactoryGame/Private/FactoryTechTreeWidget.cpp                              # 面板/节点 1 px + 角标 + token
Source/FactoryGame/Private/WorldSelfCheck.cpp                                     # HUD 四项检查加严（无键位/建造门控/帮助行）
Source/FactoryGame/Private/FactoryMachinePanelWidget.cpp / FactoryGameFlow.cpp    # 面板/提示文案去键位
Source/FactoryGame/Core/Space/SpaceScan.cpp / SpaceCargoLink.cpp                  # 仅 unity 同名符号改名（构建阻塞，见 §3.1）
build/run-s27-build/test/shots/selfcheck/regression.bat                           # 私有脚本（build/ 不入库）
game/阶段/assets/S27/*.png                                                        # 4 张 1080p + 2 张对比
game/阶段/S27 UI科幻实用主义 完成报告.md                                           # 本报告
game/12 分阶段执行计划.md                                                         # §5 进度表 S27 行
```

---

## 2. 怎么验证（真跑输出）

### 2.1 构建

```powershell
cmd /c "D:\ue\UE_5.8\Engine\Build\BatchFiles\Build.bat WorldEditor Win64 Development `
  -Project=E:\gameset\World.uproject -WaitMutex -FromMsBuild -NoUBA > E:\gameset\build\ue-build-ui2.log 2>&1"
# EXIT=0
```

`build\ue-build-ui2.log` 尾部（最后一次增量：编译 `FactoryS27Commands.cpp` → 链接 lib/dll → 成功）：

```text
[14/17] Compile [x64] FactoryS27Commands.cpp [NoUba]
[15/17] Link [x64] UnrealEditor-FactoryGame.lib [NoUba]
[16/17] Link [x64] UnrealEditor-FactoryGame.dll [NoUba]
[17/17] WriteMetadata WorldEditor.target [NoUba]

Total time in Unreal Build Accelerator local executor: 16.04 seconds
Output binary: D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe

Result: Succeeded
Total execution time: 17.42 seconds
```

> 期间并行 S26 地形窗口正把 `WorldGenVersion` 从 2 升到 3：先是 `SaveFormat.h` static_assert 失败、`TerrainGenerator.cpp` 签名/符号暂时不一致，导致 S27 构建被挡了两轮；等对方把 `SaveFormat.h` 同步到 3 后同一命令 `Succeeded`。S27 没有改 `FactorySim/FactorySave`，只在 `Core/Space` 做了两处**纯符号改名**解 unity 冲突（§3.1）。

### 2.2 `world.s27test`（真实 UI 入口）

```powershell
cmd /c E:\gameset\build\run-s27-test.bat
# S27TEST_EXIT=0
```

真跑原文（`build/s27-test.log`）：

```text
[S27][TEST] CHECK hud_metrics=PASS status="电力 100% · 生命 3/3 · 威胁 0" power="电力 100%   （1000 / 500 kW）"
[S27][TEST] CHECK goal_one_line=PASS goal="下一解锁 · 石料加工（10 点）"
[S27][TEST] CHECK no_key_text=PASS controls="" welcome="战役开局 · 起始产线运行中 · 3 个 POI 在 300 m 内"
[S27][TEST] CHECK hotbar_ten=PASS slots=10 visible=1 line="1:研究包×40 · 2:电路板×20 · ... · 0:石料×50"
[S27][TEST] CHECK build_hint_gated=PASS hiddenBefore=1 shownInBuild=1 hiddenAfter=1 palette=24
[S27][TEST] CHECK crosshair_1px=PASS minExtent=1.00
[S27][TEST] CHECK interaction_line=PASS interaction="采矿机　·　打开机器面板"
[S27][TEST] CHECK help_rows=PASS groups=5 rows=21 columns=5 移动:4 建造:6 交互:2 界面:7 存档:2
[S27][TEST] CHECK help_toggle=PASS opened=1 mode=GameAndUI closed=1 mode=GameOnly
[S27][TEST] CHECK goal_fold=PASS before=1 folded=1 unfolded=1
[S27][TEST] CHECK settings_controls_keys=PASS settings=1 keys="移动：W A S D ... 存档：F5 快速存档 / F9 快速读取"
[S27][TEST] CHECK welcome_one_line=PASS welcome="战役开局 · 起始产线运行中 · 3 个 POI 在 300 m 内"
[S27][TEST] RESULT: PASS (12 checks, pass=12 fail=0)
```

- 建造门控是真实进入/离开建造相机后读 HUD 可见性，不是读静态字段；
- F1 开关检查了 `GameAndUI`↔`GameOnly` 和快捷栏收起/恢复；
- 交互提示检查要求“一行 + 含 `·` + 无换行”，日志里记录的是清除前的真实行（`采矿机　·　打开机器面板`）。

### 2.3 截图（1920×1080）

```powershell
cmd /c E:\gameset\build\run-s27-shots.bat
# build/s27/s27shots.log：
# [S27][SHOT] requested .../S27_hud.png        -> 1920 x 1080
# [S27][SHOT] requested .../S27_help.png       -> 1920 x 1080
# [S27][SHOT] requested .../S27_controls.png   -> 1920 x 1080
# [S27][SHOT] requested .../S27_hud_build.png  -> 1920 x 1080
# [S27][SHOT] done shots=4
```

| 文件 | 大小 | 内容 |
|---|---:|---|
| `S27_hud.png` | 1,990,088 B | 极简游戏 HUD：一行状态/一行目标/10 格快捷栏/1 px 准心，**无键位长文** |
| `S27_help.png` | 480,430 B | F1 帮助浮层：5 列 21 行键位、角标、1 px 键帽 |
| `S27_controls.png` | 471,038 B | 设置→控制：灵敏度/平滑/反转 Y + 4 列键位网格（与 F1 同表） |
| `S27_hud_build.png` | 2,002,184 B | 建造模式：左下建造提示 + 右下 23 项建造栏（只在建造模式出现） |
| `S27_compare_before_after.png` | 2,400,782 B | 改前（S25 同图/同出生点）↔ 改后并排，黄框标出被删掉的 WASD 键位块 |
| `S27_compare_hud_top.png` | 761,218 B | 两张图的顶部 340 px 裁剪（左侧/右侧对照） |

> 对比图的“改前”来自 `game/阶段/assets/S25/S25_hotbar.png`（同一张 `L_World`、同出生点、同一工厂；S25 当时建造栏常驻所以画面里也有建造 UI）。相机朝向与帧号不逐像素一致，**不是 pixel-perfect 同机位**，人工对比时请看 HUD 布局而不是场景像素。

### 2.4 `world.selfcheck`（10/10，两遍）

```powershell
# commandlet
UnrealEditor-Cmd.exe E:\gameset\World.uproject -run=SelfCheck -unattended -nosplash -nullrhi `
  -stdout -log -abslog=E:\gameset\build\s27\selfcheck-commandlet.log
# EXIT=0

# 游戏内
UnrealEditor.exe ... /Game/Maps/L_World -game -RenderOffscreen -ForceRes -ResX=1280 -ResY=720 `
  -ExecCmds="DisableAllScreenMessages, world.selfcheck 1" -log `
  -abslog=E:\gameset\build\s27\selfcheck-ingame.log
# EXIT=0
```

两遍都是 `SELFCHECK: PASS (10/10)`，其中 HUD 项（第 6 项）原文：

```text
6/10 hud-4-blocks PASS  status=1('电力 100% · 生命 3/3 · 威胁 0')
  goal=1('下一解锁 · 石料加工（10 点）') buildPalette=24
  hotbar=1,1('1:研究包×40 · ...') noLegacyKeys=1 buildHintHidden=1 helpRows=21/5
```

- 检查项**加严**而非放松：四块之外新增 `noLegacyKeys`（HUD 无键位长文）、`buildHintHidden`（非建造相机下建造提示必须收起）、`helpRows>=20 && groups>=4`（F1 帮助真的建出 21 行/5 组）；
- 首轮 commandlet 该项曾 FAIL（`buildPalette=0`）：无 PlayerContext 时 `UUserWidget::NativeOnInitialized` 不触发，科幻框没建树；修法是 `UFactorySciFiFrame::Create` 显式 `BuildFrame()`、`EnsureHelpForSelfCheck` 调 `EnsureLayout()`。修复后 commandlet/游戏内均 10/10。

### 2.5 ctest（当前未绿：全部失败项属于并行 S26 地形/存档分支）

```powershell
ctest --test-dir build/simtests --output-on-failure
# 0% tests passed, 1 tests failed out of 1
build\simtests\core_tests.exe
# [  FAILED  ] world.biome_coverage (1 assertion failure(s))
# [  FAILED  ] world.worldgen_version (2 assertion failure(s))
# [  FAILED  ] world.archetype_distribution (2 assertion failure(s))
# [  FAILED  ] save.migration_v1_to_v2 (3 assertion failure(s))
# [==========] 148 test(s) ran, 144 passed, 4 failed
```

- 这 4 个失败项全部是 **worldgen 版本/群系分布/原型分布/存档迁移**，UI/S27 新增代码 0 失败；
- 验证时并行 S26 窗口正在改 `TerrainGenerator`（WorldGenVersion 3）与 `SaveReader/Writer`、新增 `TerrainMigration`；当时 `build/simtests` 还是旧组合。
- **同一窗口随后重编了 `core_tests`（新增 `world.s26_*` 用例）**，S27 收尾时再跑：`159 test(s) ran, 152 passed, 7 failed`，失败全部是 `world.s26_ridged_mountains / s26_hydraulic_erosion / s26_gullies / s26_cliff_bands / s26_climate_zones / save.s26_terrain_rebuild_v2_to_v3 / world.archetype_distribution`，同时 `ctest` 在 120 s 超时（新地形用例还在迭代）。
- **如实记录：S27 本轮没有拿到「ctest 全绿」**；两次快照的失败项都落在并行 S26 的 worldgen/存档迁移/地形，不是 S27 引入（S27 没有改 Core/Sim/存档/地形生成；148 个通过用例里 UI/物品栏/交互相关全过）。

### 2.6 回归（S5/S7/S8/S14/S18/S19/S25）

真跑（`build/run-s27-regression.bat` + 单独 S25；日志 `build/s27/`）：

| 测试 | 结果 | 原文 |
|---|---|---|
| S5 `-run` | **PASS 25/25** | `checks=25 RESULT=PASS`，checksum `de5037e8b7523282` |
| S7 `-run` | **PASS 65/65 + 1 note** | `checks=65 notes=1 RESULT=PASS` |
| S8 `-run` | **PASS 57/57 + 1 note** | `checks=57 notes=1 RESULT=PASS` |
| S7 `-game`（HUD） | **PASS 67/67** | `checks=67 notes=0 RESULT=PASS`（HUD build/ghost/50 格面板） |
| S8 `-game`（HUD） | **PASS 61/61** | `checks=61 notes=0 RESULT=PASS`（tech/combat/shield/toast） |
| S14 物理 | **FAIL 15/16**：`stand_no_sink`（sink=0.0 z=2272.3 ground=2147.0 walking=1） | 其余跳跃/台阶/斜坡/碰撞/坠落/暂停/死亡/自动存档/状态机全 PASS；高度差来自并行地形 v3 的网格/查询，不是 UI |
| S18 输入/准心 | **PASS 23/23** | `RESULT: PASS checks=23 pass=23 fail=0 failures=""` |
| S19 视角平滑 | **PASS 17/17** | `checks=17 pass=17 fail=0 failures=""` |
| S25 物品栏 | **PASS 13/13** | `[S25][TEST] RESULT: PASS (13 checks)`（含拖拽/拆半/Shift/排序/筛选/数字键/双击/tooltip/存档上限） |

- S7/S8 的英文内部行 getter 全部保留，所以 `-run`/`-game` 两个口径都和 S25 一致；
- S25 的 13 项在「背包 1 px 边框 + 角标 + 提示文案去键位」之后仍全过（交互语义未动）；
- S14 唯一失败是 `stand_no_sink`，`sink=0.0`（没有下沉）但站立高度比地面高 125 cm，属并行地形窗口把分析高度/网格高度改到中间态；其余 15 项（跳跃 90 cm、45 cm 台阶、44° 斜坡、三类碰撞、8 m 交互、10 m 坠落 2 点、暂停/恢复、死亡自动读档、30 s 自动存档、六态状态机）全过。

---

## 3. 没做什么 / 已知限制（必须写清）

1. **ctest 未全绿 / S14 15-16（并行窗口）**：验证时另一个窗口正在做 S26 地形侵蚀（WorldGenVersion 3）+ 存档迁移，`build/simtests` 与 S14 的 worldgen/站立高度期望值还是旧的。失败清单已在 §2.5/§2.6 列出，全部落在 worldgen/存档迁移/地形高度，**没有 UI 项失败**。S27 没有改 `FactorySim/FactorySave` 的业务代码；等该窗口收尾后应重跑 `ctest` 与 `world.s14test 30 1 0` 各一次。
2. **unity 构建阻塞（非 S27 功能）**：新增文件让 unity 桶重排，`SpaceScan.cpp`/`SpaceWorld.cpp`/`SpaceCargoLink.cpp` 三个 `anonymous namespace` 里的 `FnvOffsetBasis/FnvPrime/Mix` 同名。为让构建通过，只在前两个文件做**纯符号改名**（`ScanFnv*`/`ScanMix`、`CargoFnv*`/`CargoMix`），不改任何行为/数据/接口；没有碰 `TerrainGenerator`、存档格式、地形生成。
3. **没有真正的等宽字体**：工程只有 Noto Sans SC 一个字体资产（S10.2 导入）。S27 用 `PadNumber/PadPercent` 固定宽度字段 + 右对齐 + 固定列宽模拟等宽数字；新增字体资产/子集化留 P2。
4. **HUD 目标折叠用 F2**：新增了一个键位（F2），已在 F1 帮助与设置-控制页列出；如果不想新增键，可以改成“只有引导完成后自动折叠”，但那会让“可折叠”变成不可手动控制。
5. **键位仍出现在这些非 HUD 位置**：F1 帮助页、设置-控制页（设计目标）；控制台 `world.help` 文本、菜单/设置中的“键位帮助”入口名、`world.*` 命令帮助文字（不是玩家 HUD）。游戏 HUD、交互提示、建造提示、背包/机器面板底部提示、菜单正文里的键位说明已移除。
6. **未 cook/打包**：按任务约束不 cook；`Content/UI/Fonts` 与 `game/阶段/assets/S27` 的打包行为未验证。
7. **截图相机不是逐像素同机位**：改前用 S25 同图/同出生点截图，朝向/帧号略有差异；对比图已在黄框标出被删除的键位块，目的是证明「元素被删了」，不是做像素 diff。
8. **帮助浮层是 viewport Z=20 的独立 widget**：能盖住暂停菜单(10)，但不是 HUD 的子页；`AFactoryPlayerController::EnsureHelpForSelfCheck()` 会在无 Slate 的 commandlet 里创建它（不 AddToViewport），只作为布局证据。
9. **没有做 1280×720/超宽屏逐分辨率截图**：沿 S25 的 1920×1080 设计 + UMG DPI 缩放；低分辨率/超宽屏可能裁切（R-S27-3）。
10. **人工检查项**（HUD 是否清爽/键位是否只在帮助与设置/建造提示是否出现/快捷栏可读）已列在 §5.4，本次只做了自动化 + 截图，没有真人录像/问卷。

---

## 4. 风险与后续

| # | 风险 | 影响 | 建议 |
|---|---|---|---|
| R-S27-1 | 并行 S26 地形/存档窗口未收尾 | ctest 4 失败、S14 `stand_no_sink` 失败，容易被误读为 S27 回归 | 该窗口收尾后重跑 `ctest` 与 `world.s14test 30 1 0`，把新期望值写进 S26 报告 |
| R-S27-2 | 统一字号/线宽后信息密度提高 | 1080p 可读，但 720p 或 4K 缩放可能过小/过密 | 补 1280×720 截图；必要时按 DPI 给最小字号 |
| R-S27-3 | F1 帮助是唯一权威键位表 | 玩家不按 F1 就不知道键位 | 菜单里的“键位帮助”入口已加；可考虑首次进入时在暂停菜单高亮该按钮 |
| R-S27-4 | 数字用定宽字段模拟等宽 | 不同字体下对齐略差 | P2 导入等宽数字字体（如 Noto Sans Mono）并只用于数字 |
| R-S27-5 | 新建科幻框用 NewObject+Initialize | 与标准 CreateWidget 路径略不同 | 已补无 PlayerContext 的建树；正常游戏仍走 NativeOnInitialized，回归已覆盖 |

---

## 5. 复现命令

### 5.1 构建

```powershell
cmd /c "D:\ue\UE_5.8\Engine\Build\BatchFiles\Build.bat WorldEditor Win64 Development `
  -Project=E:\gameset\World.uproject -WaitMutex -FromMsBuild -NoUBA > E:\gameset\build\ue-build-ui2.log 2>&1"
Get-Content E:\gameset\build\ue-build-ui2.log -Tail 8   # Result: Succeeded
```

### 5.2 验收命令

```powershell
cmd /c E:\gameset\build\run-s27-test.bat        # 12/12
cmd /c E:\gameset\build\run-s27-shots.bat       # 4 张 1080p
cmd /c E:\gameset\build\run-s27-selfcheck.bat   # commandlet + 游戏内各 10/10
cmd /c E:\gameset\build\run-s27-regression.bat  # S5/S7/S8/S14/S18/S19
```

### 5.3 ctest

```powershell
cmake -S Tools/simtests -B build/simtests
cmake --build build/simtests
ctest --test-dir build/simtests --output-on-failure
```

### 5.4 手动看 UI（人工清单）

```text
UnrealEditor.exe E:\gameset\World.uproject /Game/Maps/L_World -game -windowed -ResX=1600 -ResY=900 -nosplash
游戏内：
  [ ] HUD 是否清爽：左上只有电力/生命/威胁一行 + 一行诊断；右上只有目标一行 + 引导小字；无 WASD/F5 长文
  [ ] 键位是否只在帮助/设置：游戏 HUD、交互提示、建造提示、Tab 背包、机器面板底部都不再出现键位列表
  [ ] F1：打开帮助（5 列 21 行），F1/Esc/点击任意处关闭；打开时鼠标出现、准心消失
  [ ] 设置 → 控制：滑条/反转 Y 仍可用；下方键位网格与 F1 一致（移动/建造/交互/界面/存档）
  [ ] 建造提示是否出现：按 V 进建造相机 → 左下建造提示 + 右下建造栏出现；Esc 退出 → 两者消失
  [ ] 构建模式截图对比：建造栏 23 项（1 采矿机…23 管道 II），锁定项暗色，选中项青色
  [ ] 快捷栏可读：底部 10 格，数字 1..9/0，选中格青色框；Tab 打开背包时快捷栏收起，关闭后恢复
  [ ] 准心：1 px 细线，命中机器/矿脉/POI 分别青/绿/琥珀；命中提示只有一行短文本
  [ ] F2：目标行收起/展开
```

---

## 6. 结论

S27 把 HUD 从「信息堆叠」改成「科幻实用主义」：

- **减法**：删掉右侧 WASD 键位长文、顶部“场景就绪：按 V…”长提示、居中欢迎大卡、游戏态常驻的建造卡/建造栏；状态从 7 行压成一行，目标从大字块压成一行小字（F2 可折叠）。
- **集中**：键位只有两处 —— **F1 帮助浮层**（5 组 21 行，可在暂停菜单之上打开）与 **设置 → 控制页**（同一份 `FactoryKeys` 表），并以 `world.s27test` 反向校验 HUD 不再出现键位长文。
- **统一**：一个 `UFactorySciFiFrame` 复用出所有 HUD 块（1 px 线框 + 4 角标记 + 深色半透明底），主菜单/暂停/设置/背包/科技树只换 token 与角标，不重做布局。
- **保留**：电力/生命/威胁一行、目标一行、建造提示（仅建造模式）、建造栏（仅建造模式）、10 格快捷栏与选择格、1 px 准心与单行命中提示。
- **证据**：构建 `Result: Succeeded`、`world.s27test` **12/12**、4 张 1920×1080 截图 + 2 张改前/改后对比、`world.selfcheck` **10/10（两遍）**、S5/S7/S8/S18/S19/S25 全绿；**ctest 未绿（144/148，随后并行 S26 分支重编后 152/159 且 120 s 超时）与 S14 15/16 的失败项全部落在并行 S26 地形/存档窗口的进行中改动**，已在 §2.5/§3.1 如实列出，S27 没改 Core/Sim/存档/地形生成。
