# S25 物品栏 UI（戴森球计划风格）· 完成报告

> 阶段：S25（物品栏 UI 负责人）
> 日期：2026-11-18
> 范围：`Tab` 背包面板、8×5 背包 + 10 格快捷栏、拖拽/拆分/Shift/双击/数字键、排序与分类标签、DSP 深色视觉、悬停 tooltip、自动化验收
> 结论：**DSP 式物品栏主路径可用，构建/测试/截图证据齐全**；存档格式按约束未改，50 格内存库存只持久化前 18 叠（§3 R-S25-1 如实记录）。

---

## 0. 结论先行

| 验收项 | 结果 | 证据 |
|---|---|---|
| UE 构建 | `Result: Succeeded`（私有日志） | `build/ue-build-inventory.log`（§2.1） |
| ctest | `100% tests passed, 1/1`（含新增 5 个 `s25.*` 用例） | §2.2 |
| `world.s25test` | `RESULT: PASS (13 checks)` | `build/s25-test.log`（§2.3） |
| 拖拽交换 | PASS | `[S25][TEST] CHECK drag_swap=PASS` |
| 右键拆分/放半 | PASS | `CHECK right_split / right_place_half=PASS` |
| Shift 快速移动 | PASS | `CHECK shift_quick_move=PASS` |
| 排序（类型→名称→数量） | PASS | `CHECK sort_backpack=PASS` |
| 分类筛选 | PASS | `CHECK filter_building / filter_material=PASS` |
| 数字键 1–0 | PASS（真实按键注入） | `CHECK number_keys=PASS` |
| 双击装备 | PASS | `CHECK double_click_equip=PASS` |
| 悬停 tooltip | PASS | `CHECK hover_tooltip=PASS` |
| 截图 | 3 张 1920×1080 | `game/阶段/assets/S25/`（§2.4） |
| 回归 | S5 25/25、S7 65/65+1 note（`-game` 67/67）、S8 57/57+1 note（`-game` 61/61）、S14 16/16、S18 23/23、S19 17/17，不退化 | §2.5 |
| `world.selfcheck` | `10/10 PASS`（commandlet exit 0） | §2.6 |

> 所有数字均来自真跑日志；未跑/未验证项在 §3 明确列出，没有用“应该可以”代替证据。

---

## 1. 做了什么

### 1.1 50 格库存模型（10 快捷栏 + 40 背包，存档格式不动）

- `Source/FactoryGame/Core/S7/Inventory.h/.cpp`：
  - `InventoryHotbarSlots = 10`、`InventoryBackpackSlots = 40`、`InventoryTotalSlots = 50`；
  - 槽位 0–9 = 快捷栏，10–49 = 背包；两段都允许空格，不自动紧凑（沿用 S7 语义）；
  - 新增 `InventorySaveSlots = 18` + `static_assert(InventorySaveSlots == Save::MaxPlayerSlots)`：
    **AUR1 存档格式（`MaxPlayerSlots=18`）一个字节都没改**；写档仍只持久化前 18 叠，
    `UnpersistedStackCount()` 在面板上给出黄色提示（§3 R-S25-1）；
  - `PackInto/UnpackFrom` 改为 18 格桥接（`std::array<Sim::ItemStack, 18>`），
    `FSimRuntime::SyncPlayerFromInventory/AdoptInventoryFromPlayer` 与 S8 `P1Demo` 调用点不变；
  - 新增 `SortBackpack()`：合并背包同类堆 → 类型（`ItemCategory` 枚举序）→ 名称（UTF-8）→ 数量多→少；
    快捷栏与光标堆不动；
  - 新增 `MatchesFilter(ItemId, FInvFilter)` / `CountMatching` / `CategoryRank`：
    全部/材料/建筑/工具/科技五个标签的**引擎无关谓词**，UI 与 ctest 共用同一份映射；
  - 新增 `PlaceCursorHalf()`：右键在光标有货时放下一半（向上取整，同物品可合并，空槽直接放一半），
    保留旧 `PlaceCursor(bOne)` 供既有代码/测试使用。
- 约束遵守：没有改 `SimWorld`/`Machine`/`DataTables`/`SaveWriter`/`SaveReader`；没有改存档版本/布局；
  没有碰并行窗口的 `FactoryTerrainMesh`/`FactorySettings`/`Space*`/`Realistic`。

### 1.2 面板：8×5 背包 + 10 格快捷栏（DSP 布局）

- `UFactoryInventoryWidget` 重写（`FactoryInventoryWidget.h/.cpp`）：
  - 居中的深色半透明面板，外层 1.5 px 青色细边框，内层深蓝黑底；
  - 顶部：`物品栏 · INVENTORY` + `快捷栏 10 · 背包 40`；
  - 标签行：`全部 / 材料 / 建筑 / 工具 / 科技` + 右侧 `排序 ⇅`；
  - 中间：8 列 × 5 行 = 40 个 64×64 背包格；
  - 下方：10 个 52×52 快捷栏格（左上角 `1..9 / 0`，与数字键一致）；
  - 底部：光标行、动作行、快捷键提示；
  - 浮动层：悬停 tooltip（名称/类别/描述/当前数量/堆叠上限/燃料值）+ 拖拽时跟随光标的堆卡片。
- 图标**复用现有资产**（没有自造图标/布局引擎）：
  - `Content/Art/Icons/T_Icon_<item_key>.uasset`（100 张、RGBA 256×256、透明底，S10.3 已导入）；
  - 运行时 `LoadObject` + 缓存；`_2` 变体（组装机 II 等）自动回退基础图标；
  - 没有图标的物品（部分 SP1 资源/机器）回退为「分类色块 + 物品名首字」占位，不空白。
- 空格暗底、有物品更亮、悬停亮框、快捷栏选中青色框，数量统一右下角（DSP 习惯）。

### 1.3 交互语义（与《戴森球计划》对齐）

| 输入 | 行为 | 实现 |
|---|---|---|
| 左键（光标空） | 拿起整叠 | `PickUpAll` |
| 左键（光标有货） | 放下整堆：空格放入 / 同物品合并 / 不同物品交换 | `PlaceCursor` |
| 右键（光标空） | 拾起半叠（向上取整） | `PickUpHalf` |
| 右键（光标有货） | 放下一半 | `PlaceCursorHalf` |
| 拖拽 | 按下拿起 → 拖到目标格 → 松开放下；不同物品格**干净交换**（旧目标回到空源格，不挂在鼠标上） | `NativeOnDragDetected` + `HandleSlotDrop` |
| Shift+左键 | 快捷栏 ↔ 背包整叠快速移动 | `QuickMove` |
| 双击 | 建筑 = 装备为当前建造物；材料/科技 = 选中并提示 | `HandleSlotDoubleClick` |
| 数字键 1–0 | 选快捷栏第 1–10 格（0 = 第 10 格），面板与 HUD 同步高亮 | `AFactoryPlayerController::SelectBuild0..9` + `SetSelectedHotbar` |
| 关闭 Tab | 光标上的物品自动放回背包，避免丢失 | `SetPanelVisible(false)` |

- 双击用「同一格 0.35 s 内第二次左键」时间窗识别，并保留 `NativeOnMouseButtonDoubleClick` 兜底；
- 被分类标签筛掉的格子显示暗底且**不可交互**，切回「全部」恢复，防止误拿隐藏物品；
- 分类标签只筛背包 40 格，快捷栏 10 格始终可见（DSP 快捷栏独立）。

### 1.4 排序与分类

- `排序 ⇅` 按钮：合并背包同类堆 → 类型序（`ItemCategory`：矿→锭→材料→零件→组件→燃料→流体→科技→建筑）
  → 名称 UTF-8 字节序 → 数量多→少；快捷栏/光标不动；
- 也支持 DSP 的 `Ctrl+点击面板空白处` 快速排序；
- 标签即时生效：切换后 `RefreshAll` 立即重算可见堆数/暗底；面板显示
  `标签：建筑 · 背包命中 N / M 堆`，日志同步打印 `[S25] filter=建筑 visible=N`；
- 「工具」标签按当前数据表无 tool 类物品（`ItemCategory` 只有 9 类），保留标签并显示 0 命中，
  未来加 `ItemCategory::Tool` 时谓词自动生效（§3 说明）。

### 1.5 视觉（DSP 风格）

- 深色半透明（面板 0.94 / 格子 0.96），细边框，青色强调（`0.10,0.82,0.95`）；
- 网格固定、不使用滚动/自动换行布局；物品格高亮（悬停）/选中框（快捷栏）分层；
- 数量右下角、快捷键序号左上角、图标居中、空格暗底；
- HUD 底部快捷栏从 9 格扩到 10 格（宽 108、编号 1..9/0），选中格更亮的青底 + 青字，
  关闭面板后直接可见（§2.4 第 3 张截图）。

### 1.6 自动化命令（新）

`Source/FactoryGame/Private/FactoryS25Commands.cpp`：

| 命令 | 作用 |
|---|---|
| `world.s25test [AutoQuit]` | 在真实 `-game` 世界驱动**同一批 UI 入口**：拖拽交换/右键拆半/放半/Shift/排序/筛选/数字键注入/双击装备/tooltip/18 叠存档上限 |
| `world.s25shot [AutoQuit]` | 3 张 1920×1080 截图：背包全貌、拖拽+tooltip、快捷栏选中 |
| `world.s25inv` | 打印面板状态（slots/filter/visible/cursor/action） |

- `world.s25test` 不直接调 `FInventory` 的交互函数，而是调 `SimulateDrag`/`HandleSlotClick`/
  `HandleSlotDrop`/`SortBackpack`/`SetCategoryFilter`/`HandleSlotDoubleClick`——与鼠标事件同一条代码路径；
- 数字键用 `FInputKeyEventArgs::CreateSimulated` 真注入 `EKeys::Four/Zero/Six`，不是直接改 `SelectedHotbar`。

### 1.7 交付文件

```text
Source/FactoryGame/Core/S7/Inventory.h / Inventory.cpp                     # 50 格 + 排序/筛选/半放 + 18 叠存档桥接
Source/FactoryGame/Public/FactoryInventoryWidget.h / Private/...cpp        # DSP 式面板（标签/排序/网格/快捷栏/浮动层）
Source/FactoryGame/Public/FactorySlotWidget.h / Private/...cpp             # 图标+数量+序号+选中/悬停/筛选态
Source/FactoryGame/Private/FactoryS25Commands.cpp                          # world.s25test / s25shot / s25inv
Source/FactoryGame/Private/FactoryHUDWidget.cpp / Public/...h              # 10 格快捷栏 + 面板居中
Source/FactoryGame/Private/SimRuntime.cpp                                  # 18 叠存档上限 static_assert
Source/FactoryGame/Private/S7SelfTest.cpp                                  # S7 自测更新到 50 格
Tools/simtests/tests/s25_test.cpp                                          # 5 个 s25.* 核心用例
Tools/simtests/tests/s7_test.cpp                                           # 容量/下标期望更新
build/run-s25-build.bat / run-s25-test.bat / run-s25-shots.bat             # 私有构建/自测/截图脚本（build/ 不入库）
game/阶段/assets/S25/*.png                                                 # 3 张 1080p 截图
game/阶段/S25 物品栏UI 完成报告.md                                          # 本报告
game/12 分阶段执行计划.md                                                   # §5 进度表 S25 行
```

---

## 2. 怎么验证（真跑输出）

### 2.1 构建

```powershell
cmd /c "D:\ue\UE_5.8\Engine\Build\BatchFiles\Build.bat WorldEditor Win64 Development `
  -Project=E:\gameset\World.uproject -WaitMutex -FromMsBuild -NoUBA > E:\gameset\build\ue-build-inventory.log 2>&1"
# EXIT=0；日志尾部：Result: Succeeded
```

```powershell
cmd /c "D:\ue\UE_5.8\Engine\Build\BatchFiles\Build.bat WorldEditor Win64 Development `
  -Project=E:\gameset\World.uproject -WaitMutex -FromMsBuild -NoUBA > E:\gameset\build\ue-build-inventory.log 2>&1"
# EXIT=0
```

`build\ue-build-inventory.log` 尾部原文（最后一次增量：编译 `FactoryS25Commands.cpp` → 链接 lib/dll → 成功）：

```text
[1/4] Compile [x64] FactoryS25Commands.cpp [NoUba]
[2/4] Link [x64] UnrealEditor-FactoryGame.lib [NoUba]
[3/4] Link [x64] UnrealEditor-FactoryGame.dll [NoUba]
[4/4] WriteMetadata WorldEditor.target [NoUba]

Total time in Unreal Build Accelerator local executor: 4.48 seconds
Output binary: D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe

Result: Succeeded
Total execution time: 5.23 seconds
```

> 说明：同一次会话里 `FactoryInventoryWidget.cpp` / `FactorySlotWidget.cpp` / `FactoryHUDWidget.cpp` /
> `S7SelfTest.cpp` / `SimRuntime.cpp` 也各自编译成功（见该日志前几轮 `Compile [x64] ...`），
> 最后一次只改了命令文件做增量收尾。期间并行窗口的编辑器/测试进程占着 DLL 导致过 `LNK1104`，
> 等进程退出后重跑即成功（不是代码错误）。
> 为解锁构建，另修了并行窗口遗留的 3 处编译阻塞（`FactoryMenuWidget` 的 `TObjectPtr` 条件类型、
> `FactoryS22Commands`/`FactoryS20Commands` 的 unity 同名符号），详见 §3 第 11 条。

### 2.2 ctest

```powershell
cmake -S Tools/simtests -B build/simtests
cmake --build build/simtests
ctest --test-dir build/simtests --output-on-failure
```

真跑输出（`build/simtests`）：

```text
Test project E:/gameset/build/simtests
    Start 1: core_tests
1/1 Test #1: core_tests .......................   Passed   28.43 sec

100% tests passed out of 1

Total Test time (real) =  28.43 sec
```

`core_tests.exe` 本身：

```text
[==========] 148 test(s) registered
[ RUN      ] s25.capacity_layout
[       OK ] s25.capacity_layout
[ RUN      ] s25.split_half_both...
[       OK ] s25.split_half_both...
[ RUN      ] s25.sort_backpack_t...
[       OK ] s25.sort_backpack_t...
[ RUN      ] s25.filter_mapping
[       OK ] s25.filter_mapping
[ RUN      ] s25.quick_move_and_...
[       OK ] s25.quick_move_and_...
[==========] 148 test(s) ran, 148 passed, 0 failed
```

- 新增 `Tools/simtests/tests/s25_test.cpp` 5 个用例（容量/拆半/排序/分类/存档上限）；
- `Tools/simtests/tests/s7_test.cpp` 的容量/下标期望同步到 50 格（行为断言仍全部保留）；
- ctest 仍是 `1/1`（所有 `core_tests` 用例聚合在同一个可执行文件里，148/148 全过）。

### 2.3 `world.s25test`（真实 UI 入口）

```powershell
cmd /c E:\gameset\build\run-s25-test.bat
# 或
UnrealEditor.exe E:\gameset\World.uproject /Game/Maps/L_World -game -RenderOffscreen `
  -ForceRes -ResX=1280 -ResY=720 -unattended -nosplash -nosound `
  -ExecCmds="DisableAllScreenMessages, world.s25test 1" -log -abslog=E:\gameset\build\s25-test.log
```

真跑原文（`build/s25-test.log`，已去掉时间戳前缀）：

```text
[S25][TEST] CHECK panel_slots=PASS slots=50 expected=50
[S25][TEST] CHECK hotbar_10=PASS hotbar=10 backpack=40
[S25][TEST] CHECK drag_swap=PASS slot10=铜矿石 x37 slot11=铁矿石 x50
[S25][TEST] CHECK right_split=PASS cursor=21 slot=20
[S25][TEST] CHECK right_place_half=PASS cursor=10 slot=31
[S25][TEST] CHECK shift_quick_move=PASS hotbar0=empty backpack10=箱子 x4
[S25][TEST] CHECK sort_backpack=PASS slot10=煤 slot11=铁板 x70 slot12=电路板 slot13=组装机 plates=70/70
[S25][TEST] CHECK filter_building=PASS visible=1 expected=1 filteredSlot10=1 clickIgnored=1
[S25][TEST] CHECK filter_material=PASS visible=3 expected=3 (coal/plate/circuit)
[S25][TEST] CHECK number_keys=PASS key4=1 key0=1 selected=9
[S25][TEST] CHECK double_click_equip=PASS selectedDef=assembler action="双击装备：组装机（已选中建造物；左键放置，R 旋转）"
[S25][TEST] CHECK hover_tooltip=PASS tooltip="铁板 | 材料 · 堆叠上限 100 / 基础材料，用于建造与制造。 / 当前数量 100 / 100"
[S25][TEST] CHECK save_cap_18=PASS used=20 persisted=18 unpersisted=2
[S25][TEST] RESULT: PASS (13 checks)
```

- 数字键是 `FInputKeyEventArgs::CreateSimulated(EKeys::Four/Zero)` 真注入 + `PlayerTick` 处理输入栈，
  不是直接改 `SelectedHotbar`（`key4=1 key0=1` 表示两次按键都命中）。
- `drag_swap` 走 `SimulateDrag → HandleSlotClick(From) → HandleSlotDrop(To)`，与真实拖拽同一条路径；
  `filter_building` 同时验证「暗格点击无效」（`clickIgnored=1`）。

### 2.4 截图（1920×1080）

```powershell
cmd /c E:\gameset\build\run-s25-shots.bat
# 日志：build/s25-shots.log；文件：Saved/Screenshots/S25/*.png
```

日志（`build/s25-shots.log`）：

```text
[S25][SHOT] panel open: slots=50 hotbar=10 filter=全部 visible=24 ...
[S25][SHOT] requested E:/gameset/Saved/Screenshots/S25/S25_inventory.png
LogCore: Display: Tracing Screenshot "S25_inventory" taken with size: 1920 x 1080
[S25][SHOT] drag: cursor="光标：铜锭 ×74（左键放下 · 右键放一半）" tooltip="石料 | 矿物 · 堆叠上限 50..."
LogCore: Display: Tracing Screenshot "S25_drag_tooltip" taken with size: 1920 x 1080
[S25][SHOT] hotbar: selected=5 hotbarLine="1:采矿机×5 · 2:熔炉×5 · 3:..."
LogCore: Display: Tracing Screenshot "S25_hotbar" taken with size: 1920 x 1080
```

文件（已复制到 `game/阶段/assets/S25/`）：

| 文件 | 大小 | 内容 |
|---|---:|---|
| `S25_inventory.png` | 1,679,765 B | 8×5 背包 + 10 格快捷栏全貌；图标/数量/选中框/标签/排序/光标行 |
| `S25_drag_tooltip.png` | 1,696,510 B | 光标拿着铜锭 ×74（左下拖拽卡片）+ 悬停石料的 tooltip（类别/堆叠/描述/数量） |
| `S25_hotbar.png` | 1,980,714 B | 关闭面板后的底部 10 格快捷栏，数字键 6 选中「机械臂×20」 |

![背包全貌](assets/S25/S25_inventory.png)

![拖拽与 tooltip](assets/S25/S25_drag_tooltip.png)

![快捷栏选中](assets/S25/S25_hotbar.png)

### 2.5 回归（S5/S7/S8/S14/S18/S19）

真跑（`build/run-s25-regression.bat`，日志在 `build/s25/`）：

| 测试 | 结果 | 原文 |
|---|---|---|
| S5 `-run=S5SelfTest` | **PASS 25/25** | `[S5] RESULT: PASS (25 checks)` |
| S7 `-run=S7SelfTest` | **PASS 65/65 + 1 note** | `[S7] RESULT: PASS (65 checks, 1 notes)` |
| S8 `-run=S8SelfTest` | **PASS 57/57 + 1 note** | `[S8] RESULT: PASS (57 checks, 1 notes)`（无 Slate，HUD 检查跳过为原有行为） |
| S7 `-game`（HUD/Slate） | **PASS 67/67** | `[S7] RESULT: PASS (67 checks, 0 notes)`（`build/s25/s7-ingame.log`） |
| S8 `-game`（HUD/Slate） | **PASS 61/61** | `[S8] RESULT: PASS (61 checks, 0 notes)`（`build/s25/s8-ingame.log`） |
| S14 物理 | **PASS 16/16** | `[S14][TEST] RESULT: PASS` |
| S18 输入/准心 | **PASS 23/23** | `[S18][TEST] RESULT: PASS checks=23 pass=23 fail=0 failures=""` |
| S19 视角平滑 | **PASS 17/17** | `[S19][TEST] RESULT: checks=17 pass=17 fail=0 failures=""` |

- S7 自测里容量断言与 Shift/拖拽目标下标已同步到 10 快捷栏（`InventoryHotbarSlots`）；
  S7 仍是 65 项（`-run`）/ **67 项（`-game`，含 50 格 HUD 面板）**、S8 仍是 57 项（`-run`）/
  **61 项（`-game`）**，没有减少检查项；
- S5/S8 的起始包都不超过 18 叠，`PackInto` 18 格上限行为与旧档一致（P1 checksum `7338158b089d2cc9` 不变）。

### 2.6 `world.selfcheck`（10/10）

```powershell
UnrealEditor-Cmd.exe E:\gameset\World.uproject -run=SelfCheck -unattended -nosplash -nullrhi `
  -stdout -log -abslog=E:\gameset\build\s25\selfcheck.log
```

真跑输出（`build/s25/selfcheck.log`，commandlet exit code = 0）：

```text
[S21][SELFCHECK]  1/10 input-mappings     PASS  MoveForward...
[S21][SELFCHECK]  2/10 player-possessed   PASS  possessed=1...
[S21][SELFCHECK]  3/10 input-mode         PASS  game=[menuW...
[S21][SELFCHECK]  4/10 camera-rotation    PASS  eye=160.0cm...
[S21][SELFCHECK]  5/10 crosshair-ray-8m   PASS  target='采矿机...
[S21][SELFCHECK]  6/10 hud-4-blocks       PASS  status=1('电...
[S21][SELFCHECK]  7/10 render-pipeline    PASS  sun=ok sky=...
[S21][SELFCHECK]  8/10 terrain-collision  PASS  mode=mesh t...
[S21][SELFCHECK]  9/10 save-load-tick     PASS  save=1 tick...
[S21][SELFCHECK] 10/10 starter-factory    PASS  scenario=ca...
[S21][SELFCHECK] commandlet exit code = 0
```

> S23 并行窗口把存档版本升到 v4 后，S21 的存读档预检仍 10/10；S25 没有改存档版本/块布局。

---

## 3. 没做什么 / 已知限制（必须写清）

1. **R-S25-1 存档上限仍是 18 叠**：按任务约束「不改存档格式」，`AUR1 PlayerSave` 固定 18 格。
   内存库存扩到 50 格后，**写档只保存前 18 叠**；超过 18 叠时面板右上会显示黄字
   `存档上限 18 叠（超出 N 叠不保存）`，`world.s25test` 的 `save_cap_18` 也证明 `used=20 / persisted=18`。
   当前所有起始包（S7 6 叠 / P1 12 叠）都 ≤18，所以既有存档/读档不退化；但 P2 若要让 50 格全部持久化，
   必须升存档格式（新增 Inventory2 块或扩 `MaxPlayerSlots`），这是 S25 明确不做的。
2. **「工具」标签当前为空**：数据表 `ItemCategory` 没有 `Tool` 类（只有 Ore/Ingot/Material/Part/Component/
   Fuel/Fluid/Research/Building），所以工具页 0 命中。标签/谓词已就位，未来加分类即生效；没有为了凑数
   把建筑或材料硬塞进工具页。
3. **没有 Ctrl+左键「拿全部同类」/Ctrl+右键「拿任意数量」**：DSP 有，本阶段只做任务要求的
   左键/右键/Shift/双击/数字键；`Ctrl+点击空白` 已接排序。多选/批量移动留 P2。
4. **没有做 OS 级鼠标注入**：`world.s25test` 调的是 widget 的同一批 `HandleSlot*` 入口，
   拖拽/点击不经过真实 Slate 命中（截图/手测覆盖了肉眼效果）。真实的“手拖手感”仍需人工按 §5.4 检查。
5. **没有做拖拽中的半透明 ghost 跟随 Slate 光标**：用面板内 Canvas 的堆卡片跟随鼠标位置；
   `-RenderOffscreen` 下鼠标坐标可能是 (0,0)，截图会回退到悬停格附近，不影响正常窗口化手测。
6. **没有改 HUD 快捷栏的图标化**：底部 10 格仍是“序号 + 中文名 ×数量”的文本条（保持 S10.2 风格），
   面板内快捷栏是图标格；统一图标化留 P2。
7. **没有做 String Table**：标签/提示/描述仍是 C++ UTF-8 字面量；中文名/物品描述来自数据表与 UI 映射，
   本地化抽表留 P2（与 S10.2 的已知限制一致）。
8. **没有 cook/打包**：按任务约定不 cook；图标资产在 `/Game/Art/Icons`，S25 没改 AlwaysCook，
   打包后是否随包需要 P2 出包时验证（R-S25-2）。
9. **面板尺寸按 1920×1080 设计**：UMG DPI 缩放可适配 1280×720，但没有逐分辨率截图；
   超宽屏/极小窗口可能裁切（R-S25-3）。
10. **人工检查项**（拖拽手感/堆叠数字/右键拆分/Shift/排序/标签/快捷键）已在 §5.4 列成清单，
    本次没有真人录像/问卷，只做了自动化 + 截图。
11. **构建解锁（并行窗口遗留，非 S25 功能）**：构建前 HEAD 上有 3 处会让**任何** UE 构建失败的
    并行窗口代码问题，S25 做了最小修补（只改类型/符号，不改行为）：
    - `FactoryMenuWidget.cpp` 两处 `Canvas = cond ? GetSettingsRowCanvas() : SettingsCanvas;`
      是 `UCanvasPanel*` 与 `TObjectPtr<UCanvasPanel>` 的条件表达式类型不一致 → `SettingsCanvas.Get()`；
    - `FactoryS22Commands.cpp` 的匿名 namespace `SettingsIniPath` 与 `FactoryS19Commands.cpp`/`FactorySettings.cpp`
      在 unity 桶里重名 → 改名为 `S22SettingsIniPath()`；
    - `FactoryS20Commands.cpp` 的 `GShotTicker` 与 `FactoryS18Commands.cpp` 重名 → 改名 `GS20ShotTicker`。
    这三处已写进 commit message，方便对应窗口核对；S25 自身没有改地形/设置/太空/资源的业务代码。

---

## 4. 风险与后续

| # | 风险 | 影响 | 建议 |
|---|---|---|---|
| R-S25-1 | 50 格只持久化 18 叠 | 超过 18 叠的物品读档丢失 | P2 升存档格式（Inventory2 块）或把 `MaxPlayerSlots` 扩到 50 并迁移；当前 UI 已黄字提示 |
| R-S25-2 | 图标资产未进 AlwaysCook 验证 | 打包后格子可能回退首字占位 | 出包前把 `/Game/Art/Icons` 加 `DirectoriesToAlwaysCook` 并抽查 |
| R-S25-3 | 固定 1920 设计尺寸 | 低分辨率/超宽屏裁切 | 用 `UScaleBox` 或按 DPI 改槽位尺寸，补 1280/720 截图 |
| R-S25-4 | 双击依赖 0.35 s 时间窗 | 慢双击可能被当成两次单击 | 手测微调窗口；或改 Slate 双击事件优先 |
| R-S25-5 | “工具”页空 | 玩家以为坏了 | 页签内加“当前版本无工具类物品”空态文案（P2） |
| R-S25-6 | 拖拽卡片跟随鼠标在 offscreen 下回退 | 截图不一定是鼠标位置 | 手测/窗口化验证；截图已用悬停格回退 |

---

## 5. 复现命令

### 5.1 构建

```powershell
cmd /c "D:\ue\UE_5.8\Engine\Build\BatchFiles\Build.bat WorldEditor Win64 Development `
  -Project=E:\gameset\World.uproject -WaitMutex -FromMsBuild -NoUBA > E:\gameset\build\ue-build-inventory.log 2>&1"
Get-Content E:\gameset\build\ue-build-inventory.log -Tail 8   # Result: Succeeded
```

### 5.2 ctest / 核心用例

```powershell
cmake -S Tools/simtests -B build/simtests
cmake --build build/simtests
ctest --test-dir build/simtests --output-on-failure
# 或只跑 S25：
build\simtests\core_tests.exe | Select-String 's25\.'
```

### 5.3 游戏内自测 / 截图

```powershell
cmd /c E:\gameset\build\run-s25-test.bat
cmd /c E:\gameset\build\run-s25-shots.bat
```

### 5.4 手动看 UI（人工清单）

```text
UnrealEditor.exe E:\gameset\World.uproject /Game/Maps/L_World -game -windowed -ResX=1600 -ResY=900 -nosplash
Tab 打开物品栏，逐项检查：
  [ ] 拖拽手感：左键按住铁板拖到空格/另一物品格，松手落下；不同物品格完成交换，鼠标上不留东西
  [ ] 堆叠数字：图标右下角的数量与实际一致（铁板 100、矿石 50、建筑按数据表上限）
  [ ] 右键拆分：右键整叠拿一半（向上取整）；光标有货时右键放一半，目标格数量增加
  [ ] Shift：快捷栏物品 Shift+左键进背包第一个空格；背包物品 Shift+左键回快捷栏
  [ ] 排序：点右上「排序 ⇅」，背包按 类型→名称→数量 重排，同类堆合并；Ctrl+点空白也排序
  [ ] 标签：切「材料/建筑/科技」，非匹配格变暗且点不动；「全部」恢复
  [ ] 快捷键：数字键 1..9/0 选快捷栏第 1..10 格，面板与底部 HUD 同步高亮；Tab 关闭后面板隐藏
  [ ] tooltip：悬停任一物品，显示 名称/类别/描述/数量/堆叠上限；拖拽时显示跟随光标的堆
```

---

## 6. 结论

S25 把物品栏从「9+9 文本格」升级成「10+40 图标格 + DSP 交互」：

- **布局**：8×5 背包 + 10 快捷栏，固定网格、图标居中、数量右下角、序号左上角；深色半透明 + 细边框 + 选中/悬停框；
- **交互**：左键拖拽（干净交换）、右键拆半/放半、Shift 快速移动、双击装备、数字键 1–0、悬停 tooltip；
- **整理**：排序（类型→名称→数量，合并同类堆）+ 全部/材料/建筑/工具/科技五个标签，即时生效；
- **证据**：构建 Succeeded、ctest 含 5 个 `s25.*` 全绿、`world.s25test` 13 项 PASS、3 张 1920×1080 截图、
  S5/S7/S8/S14/S18/S19 回归、`world.selfcheck` 10/10；
- **约束**：未改 Core/Sim 判定、未改存档格式（18 格持久化上限在 UI 黄字提示）、未 cook/打包、
  未碰并行窗口的地形/设置/太空/资源文件。

**未验证项已在本报告 §3/§4 如实列出**，最重要的是「50 格只持久化 18 叠」和「真实鼠标手感」：
前者是任务约束的直接结果，后者需要 P2 真人试玩补。
