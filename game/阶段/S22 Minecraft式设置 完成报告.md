---
title: S22 Minecraft式设置 完成报告
tags:
  - 阶段报告
  - 设置
  - UI
  - 持久化
  - Minecraft
status: 已完成（一个选项页 + 四分类行式列表 / 滑条·开关·循环按钮 / 改动即预览 / 完成=Esc 保存 / 恢复默认只重置当前分类 / 8+10 项真跑 / 3 张 1080p / 回归全绿）
owner: S22 Minecraft 式设置
updated: 2026-11-18
---

# S22 Minecraft式设置 · 完成报告

> [!success] 结论先行
> 用户要求「设置修改成 Minecraft 一样的逻辑」。本轮把 S10.4 的四行设置页**整体重做成
> Minecraft 的 Options 逻辑**，而不是只加几个控件：
>
> 1. **一个「选项」总页面**：顶部 `视频 / 音频 / 控制 / 语言` 四个分类标签，下面全部是
>    **行式列表（label + 控件）**；
> 2. **控件类型齐全**：滑条（拖动 + 显示当前值）、开关（开/关）、循环按钮（低→中→高、
>    窗口↔全屏、分辨率三档、语言两档）、操作按钮（完成 / 恢复默认）；
> 3. **保存语义严格按 Minecraft**：
>    - 打开设置：从磁盘读回已保存值并应用，同时记录 **baseline（已保存值）** 与
>      **factory defaults（恢复默认基准）**；
>    - 拖动滑条 / 切换档位：**立即应用到运行时** + 标记「未保存」，**不写 ini**；
>    - 点「完成」→ 写 `GameUserSettings.ini` 并返回上一级；
>    - **按 Esc = 同「完成」**（保存并返回），**没有取消/还原按钮**；
>    - 「恢复默认」→ 只把**当前分类**重置为 factory defaults（预览，不保存，需完成/Esc）；
>    - 重新打开设置 → 再次从磁盘读回，显示**已保存值**，不是上次未保存的临时值。
> 4. **入口统一**：主菜单「设置」与暂停菜单「设置」进同一个页面，完成后返回进入前的页面。
>
> 验收（真跑贴输出）：构建 **Result: Succeeded**（`build/ue-build-mcsettings.log`，14 actions，
> `EXIT=0`）；`world.s22test` 两遍 **8/8 + 10/10 PASS**（改主音量 65 时 ini 仍是 80 且 dirty=1；
> Esc 后 ini 37 / 画质低；新进程读回 37 / 0；恢复默认预览时 ini 不变，完成后 80 / 画质高落盘；
> 重开显示已保存值）；ctest **131/131**、S5 **25/25**、S7 **65/65+1 note**、S8 **57/57+1 note**
> （P1 `7338158b089d2cc9` 不变）、S14 **16/16**、S18 **23/23**、S19 **17/17**、菜单 A/B/C/D、
> 存读档 overall **PASS**；3 张 **1920×1080** 截图（视频 / 音频 / 控制页）。
>
> **约束**：未改 `Source/FactorySim/**`、`Source/FactorySave/**`（Core/Sim 判定与存档格式）、
> 地形生成、渲染管线；未 cook/打包；只改设置 UI / 持久化 / 应用逻辑、验收命令与报告。

---

## 1. 用户要求 → 实现映射

| 用户要求 | 落地 | 证据 |
|---|---|---|
| 一个「选项」总页面，行式列表（label + 控件） | `UFactoryMenuWidget::BuildSettingsScreen`：4 个分类 Canvas + 每行左 label 右控件 | 3 张截图 |
| 视频：窗口模式 / 分辨率 / 画质 / 亮度 / 垂直同步 | `set.video.window`（循环）、`set.video.resolution`（循环）、`set.video.quality`（循环）、`set.video.brightness`（滑条）、`set.video.vsync`（开关） | `S22_video.png` |
| 视频：渲染距离 / 植被密度（若已有） | 工程没有对应设置项（S21 植被密度按群系硬编码），按「若已有」跳过，并在页面上写明 | 截图底部注释 |
| 音频：主音量 / 环境音 / 机器音 / UI 音（0–100 滑条） | `set.audio.master/ambient/machine/ui` 四条真滑条 | `S22_audio.png` |
| 控制：鼠标灵敏度（S19，0.2–3.0） | `set.ctrl.speed` 滑条，复用 S19 的 `LookSpeed` 管线 | `S22_controls.png` |
| 控制：视角平滑（0–10） | `set.ctrl.smooth` 滑条，复用 S19 的 dt 指数平滑 | 同上 |
| 控制：反转 Y | `set.ctrl.inverty` 开关，`AddLookInput` 里翻转 Pitch 符号 | 日志 `invertY=on/off` |
| 控制：键位列表（只读） | 两列 12 条只读文本（WASD/空格/E/左键/1–8/N/G/Tab/F5/F9/Esc） | `S22_controls.png` |
| 语言：中文 / English（无翻译标注占位） | `set.language` 循环；`English（占位）` 文案 + 页面说明 | 截图/日志 |
| 滑条：拖动、显示当前值 | 复用 S19 的轨道 + 填充 + 把手 + 数值；拖动即设值 | `world.s22shot`、`world.s19test` |
| 开关：开/关 | 循环按钮两态，label 显示当前值（`开 >` / `关 >`） | 截图 |
| 循环按钮：点击切换档位 | 窗口/分辨率/画质/语言，label 显示当前档 | 截图 |
| 操作按钮：完成 / 恢复默认 | 底栏两个按钮；Esc 与「完成」同路径 | 日志 |
| 打开设置记录默认值基准 | `OpenSettings` 记录 `SettingsBaseline`（已保存值）与 `SettingsDefaults`（factory defaults） | `entry ... baseline=... defaults=...` |
| 改动 = 立即应用 + 标记未保存 | `PreviewSettingsEdit` → `FactorySettings::Preview` + `bSettingsDirty=true` | `open_records_baseline` / `preview_runtime_applied` |
| 完成 = 写盘并关闭 | `ConfirmSettingsAndBack` → `FactorySettings::Commit` | `esc_equals_done_saves` |
| Esc = 完成（不是取消） | `AFC::HandleMenuEscape` → `ConfirmSettingsAndBack` | `[S22] ESC = Done...` |
| 不做取消/还原按钮 | UI 只有「完成」「恢复默认」；`DiscardSettingsChanges` 仅内部/验收用 | 截图 |
| 恢复默认 = 只重置当前分类，不立即保存 | `RestoreCurrentCategoryDefaults` → `ApplyCategoryDefaults` + Preview | `restore_*_preview_not_saved` |
| 重新打开显示已保存值 | `OpenSettings` 先 `LoadSavedAndApply`（从磁盘重读） | `reopen_shows_saved` |
| 两个入口同一页面 + 返回上一级 | `main.settings` / `pause.settings` 都 `OpenSettings(ReturnScreen)` | `entry_main...` / `entry_pause...` |

---

## 2. 一个「选项」总页面（行式列表 + 分类）

### 2.1 页面结构

```text
选项 · OPTIONS
  Minecraft 式：改动立即预览并标记「未保存」；「完成」或 Esc 才写入 GameUserSettings.ini；
  「恢复默认」只重置当前分类。没有取消/还原按钮。
  [ 视频 ] [ 音频 ] [ 控制 ] [ 语言 ]          <- 分类标签（选中青色）
  ┌──────────────────────────────────────┐
  │ label（左）                  控件（右）│
  │ ...                                  │
  └──────────────────────────────────────┘
  ● 未保存的更改 —— 点「完成」或按 Esc 保存并返回（没有取消）
  窗口 · 1600×900 · 画质高 · 主音量80% · 环境100% · ...
  [ 完成（Esc 保存并返回） ] [ 恢复默认（当前分类） ]
  入口：主菜单「设置」/ 暂停菜单「设置」都进这一页；完成后返回进入前的页面。
```

四个分类各自是一个全屏 `UCanvasPanel`（`SettingsRowsVideo/Audio/Controls/Language`），
切分类只切显示，**不保存、不重建控件**。标签/完成/恢复默认挂在 `SettingsCanvas` 上，
分类行挂在自己的 Canvas 上；按钮命中、滑条命中都按 `Category` 过滤，隐藏分类的控件
不会被鼠标误点。

### 2.2 控件清单

| 分类 | 行 | 控件 id | 类型 | 范围/档位 |
|---|---|---|---|---|
| 视频 | 窗口模式 | `set.video.window` | 循环 | 窗口 ↔ 全屏 |
| 视频 | 分辨率 | `set.video.resolution` | 循环 | 1280×720 → 1600×900 → 1920×1080 |
| 视频 | 画质 | `set.video.quality` | 循环 | 低 → 中 → 高 |
| 视频 | 亮度 | `set.video.brightness` | 滑条 | 0–100 |
| 视频 | 垂直同步 | `set.video.vsync` | 开关 | 关 / 开 |
| 音频 | 主音量 | `set.audio.master` | 滑条 | 0–100 |
| 音频 | 环境音 | `set.audio.ambient` | 滑条 | 0–100 |
| 音频 | 机器音 | `set.audio.machine` | 滑条 | 0–100 |
| 音频 | UI 音 | `set.audio.ui` | 滑条 | 0–100 |
| 控制 | 鼠标灵敏度 | `set.ctrl.speed` | 滑条 | 0.2–3.0×，步进 0.1 |
| 控制 | 视角平滑 | `set.ctrl.smooth` | 滑条 | 0–10 |
| 控制 | 反转 Y | `set.ctrl.inverty` | 开关 | 关 / 开 |
| 控制 | 键位（只读） | — | 文本 | 12 条 |
| 语言 | 语言 | `set.language` | 循环 | 中文（简体） ↔ English（占位） |
| 底部 | 完成 | `set.done` | 操作 | 保存并返回 |
| 底部 | 恢复默认 | `set.restore` | 操作 | 只重置当前分类 |

> 分类标签 id：`set.tab.0/1/2/3`（视频/音频/控制/语言）。

### 2.3 入口与返回

- 主菜单「设置」→ `OpenSettings(Main)`；暂停菜单「设置」→ `OpenSettings(Pause)`。
- 完成后 `ShowScreen(SettingsReturnScreen)`：主菜单进入回主菜单，暂停菜单进入回暂停菜单。
- 暂停菜单的「继续」仍然恢复游戏；设置页自身不直接 `CloseMenus`，所以不会出现
  「菜单关了但世界还暂停」的中间态。
- 控制台 `world.menu settings` 仍可直达；`world.s22test` 会分别从主菜单/暂停菜单入口验证。

---

## 3. Minecraft 式保存语义（核心）

### 3.1 状态机

```text
打开设置
  FactorySettings::LoadSavedAndApply(this)   // 从磁盘读回 + 应用到运行时（丢弃上次临时值）
  SettingsBaseline = Get();                  // 已保存值
  SettingsDefaults = Defaults();             // factory defaults
  SettingsEdit = SettingsBaseline; bDirty = false;
        │
        ├─ 拖动滑条 / 点循环 / 点开关
        │     SettingsEdit 改值
        │     FactorySettings::Preview(SettingsEdit)   // 只改运行时 + 内存，不写 ini
        │     bDirty = true; 状态行「● 未保存的更改」
        │
        ├─ 点「完成」 或 按 Esc
        │     FactorySettings::Commit()          // 写 GameUserSettings.ini
        │     bDirty = false
        │     返回 SettingsReturnScreen
        │
        ├─ 点「恢复默认」
        │     当前分类 = SettingsDefaults 的对应字段
        │     Preview(...)   // 仍然不写 ini，bDirty = true
        │
        └─ 关闭菜单（外部命令/退出）后重新打开
              OpenSettings 再次 LoadSavedAndApply → 显示已保存值
```

关键点：

1. **打开设置记录基准**：`SettingsBaseline` 是磁盘已保存值；`SettingsDefaults` 是
   factory defaults（窗口/1600×900/画质高/主音量80/环境·机器·UI100/亮度50/VSync关/
   反转Y关/中文/视角1.0×/平滑4）。「恢复默认」用的是后者，不是打开时的当前值。
2. **预览不落盘**：`FactorySettings::Preview` 只改 `GSettings` + 调用 `ApplyRuntimeDiff`
   （只应用变化的项，拖动音量/滑条时不会反复 `ApplyResolutionSettings`）；
   `SaveToDisk` 只在 `Commit`/旧 `Set*` 接口里调用。
3. **Esc = Done**：`AFactoryPlayerController::HandleMenuEscape` 遇到 `Settings` 时
   **不再 `BackFromSettings` 只返回**，而是 `ConfirmSettingsAndBack()`（保存+返回），
   日志 `[S22] ESC = Done: settings saved, back to <screen>`。
4. **没有取消**：UI 没有「取消/还原」按钮；`DiscardSettingsChanges` 仅为验收/内部回滚，
   不在页面上暴露。
5. **恢复默认不保存**：`RestoreCurrentCategoryDefaults` 只重置当前分类并 Preview，
   用户必须再点完成/Esc 才落盘。
6. **重新打开显示已保存值**：`OpenSettings` 每次先 `LoadSavedAndApply`，因此即使上一次
   通过外部路径关了菜单（没有完成），重开也会回到磁盘值。

### 3.2 与 S10.4 旧行为的差异（有意为之）

| 旧 S10.4 | 新 S22 |
|---|---|
| 点选项直接 `SetX` + `Save()`，每改一项立即写盘 | 改选项只 Preview，完成/Esc 才 Commit |
| 设置页「返回」只返回，不保存 | 完成/Esc 都保存并返回 |
| 窗口/分辨率/画质各一排并列按钮 | 循环按钮（当前档显示在按钮上） |
| 主音量只有 ±10 | 四条 0–100 滑条 |
| 没有恢复默认 | 恢复默认（当前分类） |
| 没有未保存标记 | 状态行 `● 未保存的更改` / `已保存` |

---

## 4. 控件实现（复用优先）

- **滑条**：直接复用 S19 的 `FMenuSliderMeta`（`UBorder` 轨道 + 填充 + 把手 + `UTextBlock` 数值），
  没有新写布局/拖动引擎；`HandleSliderPress / HandleSliderDrag / SetSliderValue` 仍是
  鼠标拖动与验收命令的**同一条**路径。
- **开关/循环**：复用现有 `AddButton`（`UBorder` + `UTextBlock`），label 永远显示当前值
  （`高 >`、`开 >`、`1600×900 >`），点击在 `ExecuteAction` 里改值 + Preview。
- **操作按钮**：`set.done` / `set.restore`，样式与菜单按钮一致。
- **只读键位**：`AddText` 两列文本，不做改键/输入捕获。
- **分类行 Canvas**：复用 `UCanvasPanel`，按 `Category` 过滤命中；没有新的布局系统。

> 与 S19 的兼容：`UFactoryMenuWidget::LookSpeedSliderId` / `LookSmoothingSliderId` 现在指向
> `set.ctrl.speed` / `set.ctrl.smooth`；`world.s19test` 的 `SetLookSliderViaUI` 只增加了一行
> `Menu->ShowSettingsCategory(Controls)`，仍用真实屏幕坐标按下滑条，验收路径不变。

---

## 5. 持久化与应用

### 5.1 新增/保留的 ini 键

`Saved/Config/<Platform>/GameUserSettings.ini`：

```ini
[/Script/FactoryGame.FactorySettings]
WindowMode=0
ResolutionIndex=1
Quality=2
MasterVolume=80
MouseSensitivity=170        ; S18 旧键镜像
LookSpeed=1.70000005       ; S19
LookSmoothing=7            ; S19
AmbientVolume=100          ; S22
MachineVolume=100          ; S22
UIVolume=100               ; S22
Brightness=50              ; S22
VSync=0                    ; S22（默认关：保持 S19 30/60/120 fps 验收与性能门）
InvertY=0                  ; S22
Language=0                 ; S22
```

### 5.2 应用映射

| 设置 | 运行时应用 |
|---|---|
| 窗口模式 / 分辨率 | `UGameUserSettings::SetFullscreenMode` / `SetScreenResolution` + `ApplyResolutionSettings(false)`；带 `-ForceRes/-ResX` 启动时跳过分辨率，保住截图/试玩分辨率 |
| 画质低/中/高 | `r.ScreenPercentage` 60/80/100、`r.ShadowQuality` 0/2/5、`r.PostProcessAAQuality` 0/2/4、`r.BloomQuality` 0/2/5 |
| 亮度 0–100 | `r.TonemapperGamma`：0→1.60、50→引擎默认（0/自动）、100→2.80（50 不改变默认观感） |
| 垂直同步 | `UGameUserSettings::SetVSyncEnabled` + `r.VSync` |
| 主音量 / 环境音 / 机器音 / UI 音 | 引擎 `Master` / `Music` / `SFX` / `Voice` Sound Class + 一个 transient `USoundMix` 覆盖 |
| 鼠标灵敏度 0.2–3.0× | 复用 S19：引擎轴灵敏度固定 0.07°/count，倍率乘最终 delta |
| 视角平滑 0–10 | 复用 S19：`tau = 6 ms × 等级`，`alpha = 1 - exp(-dt/tau)` |
| 反转 Y | `AFactoryPlayerController::AddLookInput` 里 `Pitch *= -1`（只翻俯仰，偏航不动） |
| 语言 | 只持久化；English 标注占位，UI 仍中文（无翻译表） |

**音频说明**：S22 时工程仍然没有音频资产（S10.4 时也如此）。四个分类已经分别接到
引擎 Sound Class，值也持久化；接入声音后立即生效，但本轮**无法做听感验证**。

**渲染距离/植被密度**：工程当前没有独立设置项（S21 植被密度按群系硬编码），按任务
「若已有」跳过，并在视频页写明，不伪造不可用选项。

---

## 6. 验收（真跑贴输出）

### 6.1 构建

```powershell
cmd /c build\run-ue-build-mcsettings.bat
```

`build/ue-build-mcsettings.log` 关键行：

```text
Invalidating makefile for WorldEditor (source file added)
Using Unreal Build Accelerator local executor to run 14 action(s)
[1/14] Compile [x64] FactorySettings.cpp [NoUba]
[2/14] Compile [x64] FactoryS22Commands.cpp [NoUba]
...
[12/14] Link [x64] UnrealEditor-FactoryGame.lib [NoUba]
[13/14] Link [x64] UnrealEditor-FactoryGame.dll [NoUba]
[14/14] WriteMetadata WorldEditor.target [NoUba]

Total time in Unreal Build Accelerator local executor: 14.40 seconds
Output binary: D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe

Result: Succeeded
Total execution time: 15.83 seconds
EXIT=0
```

> 本轮 14 个 action 里也包含工作区中其他并行任务的 `FactoryS20Commands.cpp` / `Space*.cpp`；
> S22 自己的 `FactorySettings.cpp`、`FactoryS22Commands.cpp` 与相关 unity 桶都真实编译并链接成功。

### 6.2 `world.s22test` 第一遍（默认值 → 改一项 → Esc → 落盘）

```powershell
cmd /c build\run-s22-test.bat 0
# -game -p1ref -RenderOffscreen -ForceRes -ResX=1280 -ResY=720
#   -ExecCmds="DisableAllScreenMessages, world.s22test 1 0"
```

`build/s22/s22test-restart0.log` 原文（关键行）：

```text
[S22][TEST] startup: master=80 quality=2 ini=E:/gameset/Saved/Config/WindowsEditor/GameUserSettings.ini
        | full="窗口 · 1600×900 · 画质高 · 主音量80% · 环境100% · 机器100% · UI100% ·
              亮度50 · VSync关 · 反转Y关 · 语言中文（简体） · 视角1.0× · 平滑4 / 10"
[S22][TEST] entry main.settings=1 category=video dirty=0 baseline="..."
        defaults="窗口 · 1600×900 · 画质高 · 主音量80% · ... · 视角1.0× · 平滑4 / 10"
[S22][TEST] CHECK entry_main_and_esc_done=PASS main.settings=1 videoDefault=1 clean=1 escBackToMain=1
[S22][TEST] CHECK entry_pause_and_esc_done=PASS pause.settings=1 escBackToPause=1
[S22][TEST] CHECK open_records_baseline=PASS open=1 shown=80 saved=80 preview=65 dirty=1
        status="● 未保存的更改 —— 点「完成」或按 Esc 保存并返回（没有取消）"
[S22][TEST] CHECK preview_not_saved=PASS ini master=80 (saved 80) preview=65 status="..."
[S22][TEST] CHECK reopen_shows_saved=PASS reopened=80 saved=80 dirty=0 runtime=80
[S22][TEST] CHECK preview_runtime_applied=PASS master=37 quality=0 r.ScreenPercentage=60 dirty=1
[S22][TEST] CHECK preview_ini_unchanged=PASS ini master=80 quality=2 (target 37/0)
[S22][TEST] CHECK esc_equals_done_saves=PASS screen=main ini master=37 quality=0 (expect 37/0)
[S22][TEST] RESULT: checks=8 pass=8 fail=0 failures=""
        (restart=0 master=37 quality=0 ini=E:/gameset/Saved/Config/WindowsEditor/GameUserSettings.ini)
EXIT=0
```

说明：

- `open_records_baseline` 证明打开时显示已保存值 80、dirty=0；
- 改到 65 后 `preview_not_saved` 证明**立即预览**（`FactorySettings::Get().MasterVolume==65`、
  `r.ScreenPercentage=60`）但 ini 仍 80/2；
- `reopen_shows_saved` 证明绕过完成关闭后重开显示 80，不是 65；
- `esc_equals_done_saves` 证明 Esc 真的写盘（37/0）并返回主菜单。

### 6.3 `world.s22test` 第二遍（新进程读回 → 恢复默认 → 完成）

```powershell
cmd /c build\run-s22-test.bat 1
# 新进程；ini 里是上一遍留下的 MasterVolume=37 / Quality=0
```

`build/s22/s22test-restart1.log` 原文（关键行）：

```text
[S22][TEST] startup: master=37 quality=0 ini=E:/gameset/Saved/Config/WindowsEditor/GameUserSettings.ini
        | full="窗口 · 1600×900 · 画质低 · 主音量37% · 环境100% · 机器100% · UI100% ·
              亮度50 · VSync关 · 反转Y关 · 语言中文（简体） · 视角1.0× · 平滑4 / 10"
[S22][TEST] CHECK restart_readback=PASS loaded master=37 quality=0
        | ini master=37 quality=0 (expect 37 / 0)
[S22][TEST] CHECK entry_main_and_esc_done=PASS main.settings=1 videoDefault=1 clean=1 escBackToMain=1
[S22][TEST] CHECK entry_pause_and_esc_done=PASS pause.settings=1 escBackToPause=1
[S22][TEST] CHECK open_records_baseline=PASS open=1 shown=37 saved=37 preview=65 dirty=1 ...
[S22][TEST] CHECK preview_not_saved=PASS ini master=37 (saved 37) preview=65 ...
[S22][TEST] CHECK reopen_shows_saved=PASS reopened=37 saved=37 dirty=0 runtime=37
[S22][TEST] CHECK restore_video_preview_not_saved=PASS quality=2 brightness=50 vsync=0
        | ini quality=0 (target 0) dirty=1
[S22][TEST] CHECK restore_audio_preview_not_saved=PASS master=80 (default 80)
        | ini master=37 (target 37)
[S22][TEST] CHECK restore_done_persists_defaults=PASS master=80 quality=2
        | ini master=80 quality=2
        | disk="窗口 · 1600×900 · 画质高 · 主音量80% · 环境100% · 机器100% · UI100% ·
                亮度50 · VSync关 · 反转Y关 · 语言中文（简体） · 视角1.0× · 平滑4 / 10"
        | screen=main
[S22][TEST] CHECK reopen_after_defaults=PASS master=80 (default 80) qualityLabel="高  >" dirty=0
[S22][TEST] RESULT: checks=10 pass=10 fail=0 failures=""
        (restart=1 master=80 quality=2 ini=E:/gameset/Saved/Config/WindowsEditor/GameUserSettings.ini)
EXIT=0
```

说明：

- `restart_readback` 证明**新进程**从 ini 读回 37 / 0；
- `restore_*_preview_not_saved` 证明「恢复默认」只预览（ini 仍是 37 / 0，dirty=1）；
- `restore_done_persists_defaults` 证明点「完成」后默认值 80 / 画质高落盘；
- `reopen_after_defaults` 证明重开显示默认值（80 / 高），dirty=0。

### 6.4 三张 1080p 截图（`game/阶段/assets/S22/`）

```powershell
cmd /c build\run-s22-shots.bat
# -game -p1ref -RenderOffscreen -ForceRes -ResX=1920 -ResY=1080
#   -ExecCmds="DisableAllScreenMessages, world.s22shot 1"
```

日志：

```text
[S22][SHOT] video page: category=video brightness=70% quality="高  >" vsync="开  >" dirty=1
LogCore: Display: Tracing Screenshot "S22_video" taken with size: 1920 x 1080
[S22][SHOT] audio page: master=80% ambient=70% machine=65% ui=90%
LogCore: Display: Tracing Screenshot "S22_audio" taken with size: 1920 x 1080
[S22][SHOT] controls page: speed=2.0× smoothing=6 / 10 invertY="开  >"
LogCore: Display: Tracing Screenshot "S22_controls" taken with size: 1920 x 1080
[S22][SHOT] done shots=3 restored defaults="窗口 · 1600×900 · 画质高 · 主音量80% · ..."
        ini=E:/gameset/Saved/Config/WindowsEditor/GameUserSettings.ini
EXIT=0
```

| 文件 | 尺寸 | 字节 | SHA256 前 16 |
|---|---:|---:|---|
| `S22_video.png` | **1920×1080** | 519,508 | `5DD13BB861C69540` |
| `S22_audio.png` | **1920×1080** | 495,547 | `146DD39A4724CB23` |
| `S22_controls.png` | **1920×1080** | 552,451 | `5ABD02844A9A6638` |

![视频页：窗口/分辨率/画质循环按钮 + 亮度滑条 + 垂直同步开关](assets/S22/S22_video.png)

![音频页：主音量/环境音/机器音/UI 音四条 0–100 滑条](assets/S22/S22_audio.png)

![控制页：灵敏度/平滑滑条 + 反转 Y 开关 + 只读键位](assets/S22/S22_controls.png)

> 截图演示值（亮度 70、画质高、VSync 开、音量 80/70/65/90、灵敏度 2.0×、平滑 6、反转Y 开）
> 在拍完后**恢复 factory defaults 并落盘**，不会把演示值留给下一个试玩的人。

### 6.5 回归（ctest + S5/S7/S8/S14/S18/S19 + 菜单 + 存读档）

```powershell
cmd /c build\run-s22-regression.bat
# ctest + S5/S7/S8（-run/-nullrhi）+ S14（-s7）+ S18（L_World）+ S19 + menutest + saveloadtest
```

真跑结果（日志在 `build/s22/`）：

| 测试 | 结果 | 原文 |
|---|---|---|
| ctest | **100% 1/1，131/131** | `1/1 Test #1: core_tests ... Passed 26.15 sec` / `131 test(s) ran, 131 passed, 0 failed` |
| S5 | **25/25 PASS** | `[S5] RESULT: PASS (25 checks)`；roundtrip `de5037e8b7523282` |
| S7 | **65/65 + 1 note** | `[S7] RESULT: PASS (65 checks, 1 notes)`；demo `ee55db3bc43e8291` |
| S8 | **57/57 + 1 note** | `[S8] RESULT: PASS (57 checks, 1 notes)`；P1 `7338158b089d2cc9` 不变 |
| S14 物理 | **16/16 PASS** | `[S14][TEST] RESULT: PASS`；`stand_no_sink`/`jump`/`step`/`slope`/`collision`/`interaction_range_8m`/`fall_10m_damage`/`flow_states_all` 全 PASS |
| S18 输入/交互 | **23/23 PASS** | `[S18][TEST] RESULT: PASS checks=23 pass=23 fail=0 failures=""` |
| S19 视角 | **17/17 PASS** | `[S19][TEST] RESULT: checks=17 pass=17 fail=0`；`slider_ui_drag=PASS press=1 dragging=5 point=(1161,283) -> 1.0×`；`look_speed_2x_doubles=PASS ratio=2.0000`；`settings_persist_write=PASS speed=1.70 smoothing=7` |
| 菜单 A/B/C/D | **全 PASS** | `[S10.4] menutest RESULT: A=PASS B=PASS C=PASS D=PASS` |
| 存读档 | **overall PASS** | `[S13.2] saveloadtest RESULT: ... overall=PASS` |

> S19 的 `slider_ui_drag` 在新布局里按到的是控制页的灵敏度滑条（`point=(1161,283)`），
> 说明 S22 的分类 Canvas 没有破坏 S19 的真实屏幕坐标拖动；S19 的 17/17 是在 RHI 下跑的。

---

## 7. 人工验证清单（自动化不能替代手感/听感）

请在 `-game` 窗口（1600×900 或 1920×1080）逐条打勾：

- [ ] **拖动滑条**：视频 → 亮度，按住滑条左右拖，数值实时变、画面亮度实时变；松开后
      状态行显示「● 未保存的更改」。
- [ ] **拖动音频滑条**：音频 → 主音量/环境音/机器音/UI 音，四条都能拖到 0%、50%、100%，
      数值跟随；工程暂无音频资产，接入后应有听感变化（见 §8）。
- [ ] **切换挡位**：视频 → 窗口模式点击切「窗口/全屏」、分辨率 1280↔1600↔1920、
      画质 低→中→高；每点一次按钮文字和画面立即变。
- [ ] **开关**：视频 → 垂直同步、控制 → 反转 Y 点一次「开」、再点一次「关」。
- [ ] **完成保存**：把主音量拖到 65，点「完成」→ 返回上一级；重开设置仍显示 65。
- [ ] **Esc 保存**：把画质切到「低」，按 Esc → 设置页关闭并返回上一级；重开显示「低」，
      **没有「取消/还原」按钮**。
- [ ] **恢复默认只重置当前分类**：音频页把主音量拖到 20 → 点「恢复默认（当前分类）」→
      主音量变 80、状态行变「未保存」；切到视频页，画质/亮度不应被重置；点「完成」后
      ini 才变 80。
- [ ] **重启保留**：把主音量 37、画质「低」→ 完成 → 退出游戏 → 重新启动 → 设置页显示
      37 / 低（日志 `[S22] settings loaded from disk: ...`）。
- [ ] **重新打开显示已保存值**：改一项但不点完成，直接用 `world.menu close` 关菜单，再
      打开设置 → 显示的是上次保存值，不是刚才的临时值。
- [ ] **两个入口**：主菜单「设置」和暂停菜单「设置」都进同一页；完成后分别回主菜单/
      暂停菜单。
- [ ] **语言**：语言页切到 English（占位）→ 只保存设置，UI 仍中文；说明文案明确标注占位。
- [ ] **键位只读**：控制页能看到 WASD/空格/E/左键/1–8/N/G/Tab/F5/F9/Esc，点击不会改键。

---

## 8. 已知限制 / 风险

| # | 项 | 说明 / 后续 |
|---|---|---|
| R-S22-1 | 工程没有音频资产 | 四条音量已接引擎 Master/Music/SFX/Voice Sound Class 并持久化，但本轮**无法做听感验证**；接入声音后应复测主音量/分类音量 |
| R-S22-2 | 渲染距离/植被密度不存在 | S21 植被密度按群系硬编码，没有独立设置项；按任务「若已有」跳过，页面上明确说明 |
| R-S22-3 | English 无翻译 | `Language=1` 只保存设置，UI 仍中文，按钮标注 `English（占位）`；等 FText 本地化表建立后再切 UI |
| R-S22-4 | 亮度是 `r.TonemapperGamma` 近似 | Minecraft 的亮度更接近 gamma/黑位；这里 0→1.60、50→默认、100→2.80，50 不改变默认观感；如需黑位级调整再加 `r.Gamma`/曝光 |
| R-S22-5 | 分辨率预览在 `-ForceRes/-ResX` 启动时被跳过 | 为保住 1080p 截图/试玩分辨率；正常双击（无命令行分辨率）会立即应用；日志会显示 gate |
| R-S22-6 | `settings_ini` 路径日志 | `GGameUserSettingsIni` 是相对路径；日志/命令统一用 `Saved/Config/<Platform>/GameUserSettings.ini` 的实际路径（S22 已修正） |
| R-S22-7 | `world.s19shot` 的旧设置页截图 | S19 的截图仍是旧布局；S19 的**测试**已适配新控制页并通过 17/17，截图不是 S22 交付物 |
| R-S22-8 | 没有真人手感/听感 | 自动化只证明「预览/保存/恢复默认/重启读回/UI 命中」；手感与听感请按 §7 人工清单 |
| R-S22-9 | 未 cook/打包 | 按任务约定；`dist/Windows` 仍是旧包，需要用 S22 源码重打包后才能实机看到新设置页 |
| R-S22-10 | Esc/Done 验收走同一函数而非 OS 注入 | `world.s22test` 用 `SimulateEscape()`，它调用的是与 Esc 键绑定完全相同的 `OnEscapePressed()`；没有用 SendInput/Slate automation 模拟真实按键。真按 Esc / 真点按钮请走 §7 人工清单 |

---

## 9. 复用与许可

- **复用**：S19 的 UMG 滑条（轨道/填充/把手/数值 + 拖动命中）、S10.4 的 `AddButton`/
  `AddText`/`UCanvasPanel` 菜单框架、S19 的 `LookSpeed/LookSmoothing` 相机管线、
  `UGameUserSettings`、引擎 Sound Class/SoundMix。没有新写布局引擎、没有新增第三方资产。
- **许可**：本轮未引入新的模型/材质/音频/字体资产，因此没有新的外部许可；
  原有 Noto Sans SC（SIL OFL 1.1）与 Kenney CC0 资产未改动。
- **未改**：`Source/FactorySim/**`、`Source/FactorySave/**`、地形生成、渲染管线、
  存档格式、`Content/Maps/L_World.umap`、cook/打包脚本。

---

## 10. 文件清单（主要改动）

```text
Source/FactoryGame/Public/FactorySettings.h   Private/FactorySettings.cpp
        # S22 字段：AmbientVolume/MachineVolume/UIVolume/Brightness/VSync/InvertY/Language
        # Defaults() / Preview() / Commit() / LoadSavedAndApply() / FormatFullLine()
        # ApplyRuntimeDiff（只应用变化的项）；亮度/VSync/四路 Sound Class
Source/FactoryGame/Public/FactoryMenuWidget.h  Private/FactoryMenuWidget.cpp
        # 选项总页面：4 分类标签 + 4 个行 Canvas + 行式列表
        # 7 条滑条（亮度/4 音量/灵敏度/平滑）+ 开关/循环/完成/恢复默认
        # OpenSettings 记录 baseline/defaults；Esc/完成同路径；重开从磁盘读回
Source/FactoryGame/Public/FactoryPlayerController.h  Private/FactoryPlayerController.cpp
        # 反转 Y：AddLookInput Pitch 符号；HandleMenuEscape 的 Settings = Confirm(保存+返回)
Source/FactoryGame/Private/FactoryMenuCommands.cpp
        # LogMenuState 新控件 id / 滑条值；world.menutest D 适配新控件（discard+done）
Source/FactoryGame/Private/FactoryS19Commands.cpp
        # SetLookSliderViaUI 先切到「控制」分类（S19 17/17 仍 PASS）
Source/FactoryGame/Private/FactoryS22Commands.cpp      # 新增：world.s22test / world.s22shot
game/阶段/S22 Minecraft式设置 完成报告.md                # 本报告
game/阶段/assets/S22/S22_video|audio|controls.png       # 3 张 1920×1080
game/12 分阶段执行计划.md §5                             # S22 行
build/run-ue-build-mcsettings.bat                       # 私有构建日志（build/ 被 gitignore）
build/run-s22-test.bat  build/run-s22-shots.bat  build/run-s22-regression.bat
```

---

## 11. 复现命令

```powershell
# 1) 构建（私有日志）
cmd /c build\run-ue-build-mcsettings.bat
Get-Content build\ue-build-mcsettings.log -Tail 8

# 2) S22 保存语义两遍（第一遍会先把 MasterVolume/Quality 重置成 80/2，保证确定性）
cmd /c build\run-s22-test.bat 0
Select-String build\s22\s22test-restart0.log -Pattern "S22\]\[(TEST|SETTINGS)"
cmd /c build\run-s22-test.bat 1
Select-String build\s22\s22test-restart1.log -Pattern "restart_readback|restore_done|reopen_after|RESULT"

# 3) 3 张 1080p 截图
cmd /c build\run-s22-shots.bat
Get-ChildItem E:\gameset\Saved\Screenshots\S22

# 4) 回归（ctest + S5/S7/S8/S14/S18/S19 + 菜单 + 存读档）
cmd /c build\run-s22-regression.bat

# 5) 人工：正常游戏里主菜单/暂停菜单 → 设置
#    UnrealEditor.exe E:\gameset\World.uproject -game -menu -windowed -ResX=1600 -ResY=900
```

---

## 12. 结论

S22 把设置从「一排并列按钮 + 每点立刻写盘」改成 **Minecraft 的 Options 模型**：

- **一个选项页 + 四分类行式列表**，滑条/开关/循环/操作按钮齐全；
- **打开记 baseline/defaults**，改动**立即预览并标记未保存**，**完成/Esc 才落盘**，
  **恢复默认只重置当前分类且不保存**，**重开从磁盘读回**；
- 主菜单/暂停菜单两个入口进同一页，返回上一级清晰；**没有取消按钮**；
- 新增亮度/VSync/环境音/机器音/UI 音/反转 Y/语言持久化，复用 S19 相机与现有 UMG；
- 构建 **Succeeded**、`world.s22test` **8/8 + 10/10**、3 张 **1920×1080**、
  ctest **131/131**、S5/S7/S8/S14/S18/S19/菜单/存读档**全绿**。

剩余风险集中在「没有音频资产/英文翻译/真人手感」三项（§8）；设置逻辑本身已经按
Minecraft 的 Done/Esc/Defaults 语义落地。
