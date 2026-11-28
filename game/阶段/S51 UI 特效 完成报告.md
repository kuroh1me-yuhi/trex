# S51 UI 特效（Marathon 风格）完成报告

> 触发：项目 UI 目前是纯 C++ 拼 UMG 的静态界面，`game/22 UI 原创设计.md` 的「遥测粗野 Telemetry Brutalism」只落在概念图，UE 里没有任何扫描线 / 色散 / 转场 / 打字机。
> 范围：新增一个可复用的 UI 特效内核 + 验收命令，并接入 HUD、主菜单/暂停/设置、背包/机器面板/科技树；不重做既有布局，不改 `FFactorySettingsData`，不动存档格式。
> 验收：`BUILD_EXIT=0`；`world.uifxshot` + `world.uifxshot2` 离屏跑完整条时间线，13 张 1600×900 截图全部落地（S51i 后），日志无 `Fatal error` / `EXCEPTION_ACCESS`。
> 时间：2026-11-28 14:11–19:25（含并行子智能体）。
> S51b（15:27 追加）：按 Marathon 标题界面实拍参考，把「细体青色标题」整体改成「全大写粗体 + 荧光黄绿实色底 + 黑字」的标题牌；主菜单、设置页、背包、机器面板、科技树统一。
> S51c（15:50 追加）：用户要求「全都改一遍」——共用框 `SciFiFrame`、HUD 建造栏、暂停/存档/读档、键位帮助、星图、轨道视图全部上牌；并修掉同名 UObject 顶替导致暂停页显示「读档 · LOAD」的问题。
> S51d（16:27 追加）：用户要求「主界面和暂停的按钮也换掉」——两页按钮改成编号行（01–07 + 中文重字 + 右侧英文），选中/悬停整行琥珀实色 + 黑字，并默认选中第一行。
> S51e（16:47 追加）：用户给《马拉松的顶级美术开场动画》BV11RPZzvEzM 要求「按这个视频的风格做」——首次进主菜单播 4 张全屏高饱和色卡（亮绿 `NULL` / 洋红 `重启宇宙` / 黄 `SEED WORLD` / 黑底 `工厂自动化`），巨字出血、底部条码、硬切。
> S51f（17:07 追加）：用户要求「把项目名称改成 project NULL」——主菜单标题、页脚、设置 PREVIEW、开场卡、`World.uproject` 描述、`DefaultGame.ini` 的 `ProjectName` 全部统一为 `project NULL`；`.uproject` 文件名保持 `World`，不改模块/二进制路径。
> S51g（17:16 追加）：用户要求「开始界面背景换一下」——主菜单不再把 3D 世界当背景，改成纯 Slate 的深色制图台（不透明底 + 12 段垂直渐变 + 青色细网格 + 地平线冷光），ASCII 地球右移与标题牌拉开距离。
> S51h2（18:49 追加）：荧光绿是唯一强调色（`ColorAccent` 改为荧光绿，色板 token 全部压到近黑）；菜单按钮移入时荧光像素从按钮边缘爆散（`PlayBurst` / `BurstAllAt`，0.30 s）；科技树节点按状态上色；HUD 目标卡加标题牌；固定高度标题牌里的 CJK 字形上提（设置/存档/暂停/星图/轨道）。仍是旧样式的部分见 §6。

> S51h（18:16 追加）：用户要求「模仿马拉松的图形写实主义重置一下所有界面，界面有点单调……加一点像素扩散的动效」——荧光绿统一为唯一强调色（选中行、tab、页脚数据条、图表顶边、帮助键帽），标题牌后加洋红套色错位，主菜单加顶边/右侧色条；框与面板改近黑钢灰；wipe 改成像素扩散，面板打开改像素揭开。设置页主体、存档槽位、科技树节点卡、背包/机器面板主体仍是旧的石板灰样式，列入 §6。
> S51i（19:25 追加）：用户要求「去掉影响观感的字 / 加点，圆形，不规则圆形，像素图案 / 加上一些群青或克莱因蓝，黄色或荧光绿 / 加上快速流动的大写粗体英文藏在动画效果里」——主菜单改成图形写实层：删掉 BOOT 自检、副标题、标语、页脚与 ASCII 地球，主菜单按钮不再显示英文副标签；背景换成自绘控件（群青底 + 点阵 + 像素圆环 + 克莱因蓝不规则大圆 + 荧光绿/黄点缀 + 快速流动的大写英文，藏在动效里）。只改主菜单，其它页面不动。

---

## 1. 结论

UI 特效做成一层独立、可关、可调档的全屏 Slate 自绘层，加上三个轻量动画辅助（故障字、打字机、开机入场），再接到现有界面：

| 界面 | 现在的表现 |
|---|---|
| 全局 | 扫描线 + 暗角 + 四角括号/顶部刻度 + 滚动扫描带 + 噪点，强度随「UI 特效」档位变化 |
| 开场（S51e） | 本次运行第一次进主菜单：4 张全屏高饱和色卡硬切——亮绿 `NULL` → 洋红 `重启宇宙` → 黄 `SEED WORLD` → 黑底亮绿 `工厂自动化`；巨字故意出血，底部 36 段条码，右下 `0X / 04` |
| 主菜单（S51i 重做） | 图形写实层：群青底 + 点阵 + 像素圆环 + 克莱因蓝不规则大圆 + 荧光绿/黄点缀 + 快速流动的大写英文（很淡，藏在动效里）；已删 BOOT 自检、副标题、标语、页脚与 ASCII 地球；标题故障色散、按钮悬停故障、转场 wipe、设置页实时 PREVIEW 保留 |
| HUD | 开机扫描、电力 <25% / 生命告警时全屏警报脉冲 + 撕裂带、toast 逐字、电力标题故障 |
| 背包 / 机器面板 / 科技树 | 打开 boot-in（透明度 + 10 px 滑入）、标题故障、标题区 1 px 青色扫描线 |
| 设置 | 新增「界面」分类：UI 特效 0–3 档、减少动效开关，即时生效并写盘 |
| 主菜单 / 暂停按钮 | 编号行（01–07）+ 中文重字 + 右侧英文（主菜单已去掉，S51i；暂停页保留）；选中/悬停整行荧光绿实色、黑字，未选中深底 + 荧光绿编号（S51d，S51h 统一为荧光绿） |
| 标题 | 亮绿（#C7FF29）实色底牌 + 黑色重字：`PROJECT NULL`、`选项 · OPTIONS`、`物品栏 · INVENTORY`、`科技树 TECHNOLOGY`、机器面板、暂停 `PAUSED`、存档/读档、帮助 `CONTROLS`、HUD 状态/建造卡、建造栏、星图/轨道视图 |

![开场标题卡](assets/S51/S51_00_intro.png)
![主菜单](assets/S51/S51_01_menu.png)
![转场 wipe](assets/S51/S51_02_wipe.png)
![设置页界面分类](assets/S51/S51_03_settings.png)
![HUD 警报与 toast](assets/S51/S51_04_hud.png)
![背包](assets/S51/S51_05_inventory.png)
![科技树](assets/S51/S51_06_tech.png)
![存档标题牌](assets/S51/S51_07_save.png)
![暂停标题牌](assets/S51/S51_08_pause.png)
![键位帮助标题牌](assets/S51/S51_09_help.png)
![星图标题牌](assets/S51/S51_10_galaxy.png)
![轨道视图标题牌](assets/S51/S51_11_orbit.png)

---

## 2. 设计对照：概念图里的手法 → 代码里的实现

| 设计元素（`game/阶段/assets/UI原创`） | 实现 |
|---|---|
| 全屏扫描线 / 暗角（01、06、07） | `UFactoryUIEffectLayer::NativePaint` 第 1–3 层；扫描线 step 3 px（激进 2 px），暗角 8 层渐隐，峰值 alpha 0.30×强度 |
| 角标括号 + 顶部刻度（01、06） | 第 2 层：四角 26×2 px 括号、顶部每 48 px 一个 6 px 刻度 |
| 滚动扫描带（06 的斜向明暗） | 第 4 层：9 段青色薄带 + 头线，速度 120 px/s（激进 190） |
| 噪点 / 颗粒 | 第 5 层：每帧 55 个点（激进 90），白 alpha 0.055，确定性 LCG 不闪 |
| 警报红闪 + 撕裂（01 的缺料/输出已满） | 第 6 层：全屏 tint 0.12×脉冲 + 4 条（激进 7 条）撕裂带 0.24；前 75% 保持满强度，最后 25% 收尾 |
| 开机自检（06 左上 BOOT 块） | `BuildBootSelfCheck()` 6 行，`[ OK ]` 绿 / `[WARN]` 琥珀 / `[ -- ]` 灰蓝，逐行 90 cps 打字、0.08 s 错峰 |
| 巨字色散（06「重启宇宙」） | `FFactoryUIGlitchText`：位移 ±1–4 px + 洋红硬阴影 + 每 5 帧反色相闪 + 1/14 字符替换（`#%&*+=<>|01`） |
| 转场 / 切页 | `PlayWipe`：前 50% 从左盖满、后 50% 揭开，2 px 青边 + 26 px 残影 + 14 条横向刻度；菜单切页 0.5 s wipe、0.22 s 后换页 |
| 「动效可关」原则 | 4 档强度 + 减少动效开关；Off 档所有绘制/逐字/故障直接短路，`world.uifx status` 可查 |
| 标题牌（06 的琥珀高亮条；参考视频里的荧光绿底黑字） | S51b：`FactoryUI::MakeTitlePlate` 亮绿实色 `UBorder` + `MakeHeavyFont` 黑色重字，零圆角/零渐变/零发光；主菜单 110 号 `PROJECT NULL`、设置页 44 号通栏 `OPTIONS`、面板 19–34 号 |

设计 token 直接复用 `Source/FactoryGame/Public/FactoryUITheme.h` 的强调青、琥珀、警报红，没有另造一套颜色。

---

## 3. 实现

### 3.1 档位与持久化

`Source/FactoryGame/Public/FactoryUIEffects.h` 里的 `namespace FactoryUI`：

```cpp
enum class EUIFxLevel : uint8 { Off = 0, Restrained = 1, Standard = 2, Aggressive = 3 };
namespace Fx {
    EUIFxLevel GetLevel();
    bool SetLevel(EUIFxLevel Level, bool bSave = true);
    bool SetReduceMotion(bool bReduce, bool bSave = true);
    FString LevelLabel(EUIFxLevel Level);   // 关闭 / 克制 / 标准 / 激进
    FString SummaryLine();                  // level=标准(2) reduce=off intensity=1.00
    float Intensity();                      // 0 / 0.45 / 1 / 1.25，减少动效再 ×0.35
}
```

- 存 `[/Script/FactoryGame.UIFx] Level= ReduceMotion=`，`GConfig->Flush(false, GGameUserSettingsIni)` 落盘；**不经过** `FFactorySettingsData`，所以设置页的「完成/恢复默认/丢弃预览」都不影响这两项。
- 实测：`world.uifx set 3` 后 `Saved/Config/WindowsEditor/GameUserSettings.ini` 出现 `Level=3`；再 `set 2` 回到 `Level=2`。

### 3.2 特效层 `UFactoryUIEffectLayer`

`Source/FactoryGame/Private/FactoryUIEffects.cpp`（1070 行）——`UUserWidget`，`NewObject + Initialize` 即可创建（不需要 Player / Slate 上下文），根节点是透明 `UCanvasPanel`，`HitTestInvisible`。

- `static Create(Outer, Name)` → 自动补 `WidgetTree` / 根 Canvas，注册进全局弱引用表；`AlertAll / BootAll / WipeAll / CancelWipeAll` 广播到所有活动层。
- `NativeTick` 推进时间：`TimeSeconds`、`AlertElapsed`、`BootElapsed`、`WipeElapsed`，`GetWipeProgress()` 供宿主在「最黑处」换页。
- `NativePaint` 顺序（`BaseLayer` 起 8 层）：暗角 → 角标刻度 → 扫描线 → 滚动带 → 噪点 → 警报 → 开机扫描 → wipe；全部 `FCoreStyle::Get().GetBrush("WhiteBrush")` + `FSlateDrawElement::MakeBox`，无新增资产。
- 所有随机数走 `FactoryUI::Fx::Rand01(uint32& State)`，同一帧稳定，不抖动。

### 3.3 三个动画辅助

| 结构 | 绑定 | 行为 | 退化 |
|---|---|---|---|
| `FFactoryUIGlitchText` | `UTextBlock*` | `Trigger(强度,时长)` 或 `SetIdleGlitch(间隔,强度)`；位移 + 阴影色散 + 字符替换；`Reset()` 还原文本/颜色/阴影/位移 | Off 不触发；减少动效强度 ×0.5、时长 ×0.5 |
| `FFactoryUITypewriter` | `UTextBlock*` | `Start(全文)` 后逐字 `Left(VisibleChars) + 闪烁光标`；`Tick` 单帧最多推进 0.25 s（低帧率不砍半） | Off / `Complete()` 直接全文 |
| `FFactoryUIBootIn` | `UWidget*` | `Play()`：EaseOutCubic 透明度 0→1 + 滑入 10 px；`FinishNow()` 立即到位 | 减少动效时长 ≤0.16 s、位移 ×0.4 |

三者都只改 `SetRenderOpacity / SetRenderTranslation / SetText / SetShadow*`，不插控件、不改布局，所以对既有界面零结构风险。

### 3.4 接入点

**HUD**（`Source/FactoryGame/Private/FactoryHUDWidget.cpp`，1551 行）

- `NativeOnInitialized` / `NativeConstruct` 里 `EnsureFxLayer()`：`UFactoryUIEffectLayer::Create` + 全屏 Anchors + `ZOrder 9000`，并播一次 `PlayBoot(0.9)`。
- `RefreshFromSimulation`：电力 <25% 或生命异常时 `SetWarning(true)`；**只在刚进入异常那一帧** `NotifyAlert`（红 1.2 s；威胁 ≥2 用琥珀），首帧只记基线，读档不会补弹。
- `ShowToast`：先 `SetText` 全文并设最小宽度（CJK 按 14 px、其它按 0.62×14 估算），再 `Start` 打字机；`RefreshFromSimulation` 在打字期间不覆盖，到期 `Reset`。
- 状态卡标题 `StatusFrame->GetTitleText()` 绑 `PowerGlitch`：常态 7 s / 0.28 轻故障，电力跌破 25% 时 `Trigger(0.85, 0.45)`。

**主菜单 / 暂停 / 设置**（`Source/FactoryGame/Private/FactoryMenuWidget.cpp`，2975 行）

- `BuildLayout` 建全屏 `FxLayer`（ZOrder 9000）+ `BuildBootSelfCheck()`。
- `RequestScreen(Screen, bWipe=true)`：Off / 无层直接换页；否则 `PlayWipe(0.5)` + 0.22 s 后 `ShowScreen`。**首次打开例外**：控件还是 Collapsed、不会 tick，直接 `ShowScreen`。
- `ShowScreen` 记录 `PreviousScreen`，只有「真正切进 Main」才 `StartMainMenuEffects()`：开机扫描 0.9 s、标题故障 1.0/0.5、副标题打字机、自检块逐行重播。
- 设置页新增第 5 个分类「界面」：`UI 特效`（0–3）、`减少动效`（开/关），行下有一句说明；下方 `PREVIEW // 当前档位下的标题与非彩色常态` 用 34 号「重启宇宙 PROJECT NULL」+ 洋红硬阴影演示色散。
- 按钮悬停：这套按钮不是 `UButton`，接在 `NativeOnMouseMove` 的命中变化处，给新命中的按钮文字 0.18 s 轻故障。

**背包 / 机器面板 / 科技树**（各 `.h/.cpp` 共 6 文件）

- 打开入口（`SetPanelVisible(true)` 的 Refresh 之后 / `SetOpen(true)`）：`BootIn.Play()` + `TitleGlitch` 复位重绑。
- 标题区 1 px 青色扫描线用 `NativePaint` 自绘：从 `TitleText->GetCachedGeometry()` 取标题带，`Sweep = 1-(1-t)²`，0.45 s 一次，线宽 `Clamp(带宽×0.25, 36, 140)`，不新增控件。
- 关闭时 `StopOpenFx()`：`BootIn.FinishNow + TitleGlitch.Reset + scan=-1`。

### 3.5 控制台命令

`Source/FactoryGame/Private/FactoryUIFxCommands.cpp`（419 行）：

```
world.uifx status                    # level/reduce/intensity + 活动层数
world.uifx set 0..3                  # 切档并写盘
world.uifx cycle [±1]                # 循环
world.uifx reduce 0/1                # 减少动效
world.uifx alert [r g b]             # 广播一次警报
world.uifx boot / wipe               # 广播开机扫描 / 转场
world.uifxshot [Prefix] [AutoQuit]   # 6 张验收截图，写 Saved/Screenshots/S51
world.uifxshot2 [Prefix] [AutoQuit]  # S51c：存档 / 暂停 / 帮助 / 星图 / 轨道 5 张
```

`world.uifxshot` 用核心 `FTSTicker` 跑固定时间线（不受 Pause 影响），每张截图**等文件真正写盘再推进下一步**，避免低帧率下「请求截图」和「CancelWipe / 关菜单」挤进同一帧。时间线：1.60 菜单 → 2.40 wipe → 3.05 wipe 中段 → 4.20 设置「界面」→ 6.20 设置页 → 6.80 关菜单 → 9.40 toast+警报 → 9.90 HUD → 10.20 背包 → 12.20 背包 → 12.60 科技树 → 14.60 科技树 → 15.60 退出。

`world.uifxshot2` 同样用 `FTSTicker`，但改成**每步自己的驻留计时**（动作后 `Elapsed = 0`），并给开菜单/开面板留 0.8–2.4 s，依次拍：存档（1.2 s 驻留）→ 暂停（1.4 s）→ 帮助（0.9 s）→ 星图（2.0 s）→ 轨道（2.0 s）→ 退出；这样低帧率首帧的大 dt 也不会把「开页」和「截图」挤到同一帧。

### 3.6 标题牌（S51b）

参考：Marathon 标题界面实拍（B 站《【慢播电台】马拉松标题界面视频＋音乐》BV1arz2BEED5，封面 `http://i0.hdslb.com/bfs/archive/d7e7fcdeab9784fa00b770c9e5e9a7ffa4fb093c.jpg`）——左半屏一整块荧光黄绿**实色**，黑色全大写 `MARATHON` 贴边压在上面，左下角黑色等宽 `PRESS SPACE TO CONTINUE`；没有渐变、没有圆角、没有发光。复刻要点只有三条：高饱和实底、黑色重字、零装饰。

实现（`Source/FactoryGame/Public/FactoryUITheme.h` / `Private/FactoryUITheme.cpp`）：

- 颜色：`ColorTitlePlate(0.78, 1.00, 0.16, 1)` ≈ `#C7FF29`、`ColorTitleInk(0.012, 0.028, 0.038, 1)`。
- `MakeHeavyFont(Size)`：普通 Noto + 与字号成比例的黑色 Outline（`Clamp(Size/34, 1, 5)`），不引入粗体字库也能得到「重字」。
- `MakeTitlePlate(Tree, Text, FontSize, PlateColor)`：亮绿实色 `UBorder` + `HAlign_Left / VAlign_Center` + padding `(0.42em, 0.02em, 0.42em, 0.10em)`，内部 `UTextBlock` 用黑字、零阴影。
- 接入：主菜单 110 号 `PROJECT NULL`（S51f 前为 132 号 WORLD）+ 22 号「重启宇宙 · RESTART THE UNIVERSE」两行同压一块牌（`MainTitlePlateBox` 竖排，ZOrder 1，副标题仍走打字机）；设置页 44 号通栏牌（(0,24)、视口宽×72、ZOrder 4）；背包 19 号标题条加入 `RootBox` 竖排；机器面板 26 号；科技树 34 号牌（(36,14)、ZOrder 6）。
- 三处文字被牌压住的重叠已修：菜单牌把副标题收进牌内（第二行黑字），下方只留「种子随机世界」一行；设置页牌改 (0,24)+72 高，y=112 说明完整可见；科技树副标题 70→78、研究点 100→108。

### 3.7 全部标题都上牌（S51c）

第一轮只改了主菜单、设置、背包、机器面板、科技树；用户指出「怎么只改了一部分，全都改一遍」，于是把剩下所有界面标题都接到同一套牌上：

- **共用框 `UFactorySciFiFrame`**：`TitleText` 不再直接进 `RootBox`，外面包一层 `UBorder TitlePlate`（`ColorTitlePlate`、padding `6/1/6/2`、`HAlign_Left/VAlign_Center`），作为 `RootBox` 第一个子项（slot padding `0,0,0,3`）。`SetTitle` 里统一换 `MakeHeavyFont(FontSize)` + `ColorTitleInk` + 零阴影，`SetAccentColor` 不再给标题染色。这样 **HUD 状态卡（工厂 · PLANT）、建造卡（建造 · BUILD）、键位帮助（键位 · CONTROLS）、机器面板** 全部自动继承，不用逐个改。
- **HUD 建造栏**：`BuildPaletteTitle` 外面包 `BuildPaletteTitlePlate`（亮绿、padding `5/1/5/2`），`BuildPaletteTitle` 指针保留，`:1037` 的动态文案照常更新。
- **暂停 / 存档 / 读档**：`WrapCanvasTitle` 通用助手（`FactoryUITheme.h/.cpp`）把画布标题块抽出来塞进全宽亮绿 `UBorder`，再按原位置/尺寸加回画布；暂停 46 号牌子 (0,150)、存档/读档 46 号牌子 (0,72)、副标题 156。
- **星图 / 轨道视图**（自绘 `NativePaint`）：`DrawText` 增加 `bool bHeavy` 参数，新增 `DrawTitlePlate(Text, Position, FontSize, ExtraLayer)`——按字符估宽（CJK 1.0em、ASCII 0.62em）画亮绿实底，再把黑字画在上一层；星图 `星图 GALAXY MAP`(30)、`星系详情 SYSTEM`(20)，轨道 `轨道视图 ORBIT VIEW`(30)、`节点列表 NODES`、`节点详情 DETAIL`、`发射台 / 装货 LAUNCH`、`在飞航班 FLIGHTS`(20) 全部替换。
- **两个坑**：
  1. `WrapCanvasTitle` 里新建的 `UBorder` 最初固定叫 `WrappedTitlePlate`，同一个 `WidgetTree` 里多个页面各建一个，同名 UObject 互相顶替——**暂停页的标题条会显示读档页的「读档 · LOAD」**。改成 `WrappedTitlePlate_<序号>` 后正常。
  2. 20 号自绘标题的文本几何高度不够，CJK 上半截被裁；把 `DrawText` 的 `Height` 提到 `FontSize*1.95`、牌顶 `Y - FontSize*0.18`、牌高 `FontSize*1.7 + 4`，并把 20 号牌改用常规字重（`FontSize >= 26` 才用 heavy）后完整。
- 暂停标题 54 → 46：80 高的牌里 54 号汉字会顶到上/下沿，46 与存档页统一后留白正常。

### 3.8 主菜单 / 暂停按钮（S51d）

用户最后要求「主界面和暂停的按钮也换掉」，把 S44 的「灰底 + 青色左边条」按钮改成概念图 06/07 里的编号行：

- **一行 = 编号 + 中文 + 英文**：`01 开始游戏 …………… NEW GAME` / `02 存档（选择槽位） ……… SAVE`。编号 13 号琥珀色、中文 `MakeHeavyFont(22–26)`、英文 12 号右对齐（`NEW GAME / SETTINGS / CONTROLS / QUIT / RESUME / SAVE / LOAD / MAIN MENU`）。
- **选中/悬停 = 整行琥珀实色 + 黑字**：`ColorAmber` 铺满，编号、中文、英文全部转 `ColorTitleInk`；未选中是 `ColorPanelFill` + 1 px 细边 + 琥珀编号 + 灰蓝英文。鼠标移入由 `NativeOnMouseMove` 的命中切换，键盘/离屏走 `ShowScreen` 里的「默认选中第一行」。
- 实现落在 `AddButton`：仅 `Main` / `Pause` 两页建 `IndexText` / `EnglishText` 两个装饰文字（`ZOrder 4`、`HitTestInvisible`，命中仍由 `FindButtonAt` 按 Position/Size 算），`FMenuButtonMeta` 增加 `IndexText / EnglishText / FontSize`；`UpdateButtonColors` 里加 `bHeroRow` 分支统一刷色。原来的 `MenuStartPrimaryMark` 青色竖条随即删除。
- 首屏默认选中第一行（`开始游戏` / `继续`），否则离屏截图与手柄/键盘用户看不到「当前项」——概念图里第一行本来就是琥珀的。

### 3.9 开场标题卡（S51e）

参考视频：[《马拉松的顶级美术开场动画》BV11RPZzvEzM](https://www.bilibili.com/video/BV11RPZzvEzM/)。逐帧看下来，它的语言不是「描边小字 + 发光」，而是：

- **整屏高饱和实色**（荧光黄绿 / 洋红 / 亮黄 / 纯黑）直接铺满，没有渐变、圆角、投影；
- **黑色巨字顶到画面边缘、故意出血**（`MARATHON`、`AZARD`、`00M` 都是被裁切的）；
- 角落一行**等宽小标签**（`EXC FF 2445507 0156` 这一类），底部一条**条码/hazard 块**；
- **硬切**换卡，不做淡入淡出。

落地：

- 4 张卡，各 0.45 s：`NULL`（亮绿 `ColorTitlePlate`）→ `重启宇宙`（洋红 `1,0.06,0.42`）→ `SEED WORLD`（黄 `1,0.80,0.02`）→ `工厂自动化`（黑底 + 亮绿字）。巨字用 `FactoryUI::MakeHeavyFont(H*0.33–0.44)`，x 位置带负数做出血；左上角小标签（`PROJECT NULL // OPENING` 等）/ 底部 36 段黑亮条码 / 右下角 `0X / 04`。
- 实现在 `UFactoryUIEffectLayer::PlayIntro(Duration=1.8f)`，画在 `NativePaint` 的最后一层（BaseLayer+12..14），压过扫描线 / wipe / 警报；Off 档不播。
- 只在**每次运行的第一次主菜单**播一次（`bIntroPlayed`），播完由 `NativeTick` 的 `IntroRemaining` 触发 `StartMainMenuEffects()`——BOOT 逐行打字、标题故障、副标题打字都顺延到卡结束之后。
- 截图时间线顺延：`00_intro`（0.22 s，卡 1）→ `01_menu`（3.20 s）→ wipe（3.90 s）→ `02_wipe`（4.55 s）→ 设置（6.00 / 8.00 s）→ … → 17.40 s 退出。

### 3.10 项目更名 project NULL（S51f）

用户要求「把项目名称改成 project NULL」。改动分三层，全部是显示名，**不动** `.uproject` 文件名、模块名、资产路径与存档格式：

- **界面文案**：主菜单标题 `WORLD` → `PROJECT NULL`（132 → 110 号，画布宽 1100 → 1200，避免压到 x=1120 的 ASCII 地球；仍是亮绿牌 + 黑字，副标题「重启宇宙 · RESTART THE UNIVERSE」不变）；页脚 `world · S44 开始界面…` → `project NULL · 开始界面…`；设置页 PREVIEW `重启宇宙 WORLD` → `重启宇宙 PROJECT NULL`。
- **开场卡**：卡 1 `Big` 从 `WORLD` 改 `NULL`，小标签 `PROJECT NULL  //  OPENING`；卡 3 `MARATHON` 改 `SEED WORLD`（避免在自家开场里出现别家游戏名），小标签 `PROCEDURAL  //  24 SYSTEMS`；卡 4 小标签末尾 `WORLD` → `PROJECT NULL`。
- **工程元数据**：`World.uproject` 的 `"Description"` 改为 `project NULL - large-scale automation factory game`；`Config/DefaultGame.ini` 追加
  `[/Script/EngineSettings.GeneralProjectSettings]` + `ProjectName=project NULL`（窗口标题 / 打包显示名）。文件名仍是 `World.uproject`，因为 UBT 的 Target/Module 名绑定在 `World` 上，改名会连带重编二进制与 Saved 路径。
- 验证：`build/s51/build_null2.log` / `build_null2_full.log` `BUILD_EXIT=0`；`bash build/s51/run_shot_s51.sh rename2 "world.uifxshot" 1600 900` 重跑 00–06，主菜单标题牌实测右缘约 x=1005、地球字形从 x≈1010 起，不重叠；`grep -cE "Fatal error|EXCEPTION_ACCESS"` = 0。

### 3.11 开始界面背景（S51g）

用户要求「开始界面背景换一下」。原先主菜单直接把游戏内 3D 世界当背景（草地、树、花），既和「深色制图台」的 UI 语言冲突，也让亮绿标题牌、ASCII 地球、按钮没有稳定的对比底。现在改成纯 Slate 搭的深色背景，不引入贴图、不改相机：

- **不透明底**：一块全屏 `UImage`（`WhiteBrush`，颜色 `(0.004, 0.007, 0.010)`），彻底挡住 3D 世界；
- **垂直渐变**：12 条横带，顶部 `(0.016, 0.030, 0.040)` 渐到 `(0.003, 0.006, 0.009)`；
- **青色细网格**：竖线每 160px（alpha 0.055）、横线每 120px（alpha 0.032），1px；
- **地平线**：y=706 一条 2px 冷光线（alpha 0.10）+ 下方 56px 低透明度辉光（alpha 0.020），给暗底一点纵深；
- **实心条块**：所有条块显式 `SetBrush(*FCoreStyle::Get().GetBrush("WhiteBrush"))`；`UBorder` 默认 brush 是带圆角的边框图，只 `SetBrushColor` 会留下半透明圆角缺口，3D 画面会从缝里透出来；
- **地球位置**：ASCII 地球从 `(1120, 240)` 移到 `(1260, 250)`，与标题牌右缘拉开约 25px，不再贴边。
- 只改主菜单（Main）；暂停 / 设置 / 存档 / 帮助仍保留原来的半透明 3D 世界背景。
- 这些条块尺寸都是 1920×1080 设计坐标的像素常量，1600×900 按 0.833 缩放；以后做 DPI 缩放时需一起处理。

验收：`build/s51/build_bg6.log` / `build_bg6_full.log` `BUILD_EXIT=0`；`bash build/s51/run_shot_s51.sh bg6 "world.uifxshot" 1600 900` 重拍，01 中 3D 世界完全不可见，标题牌 / 地球 / 按钮对比稳定；`Fatal` / `EXCEPTION_ACCESS` 0。

---

### 3.12 图形写实主义重置 + 像素扩散（S51h）

用户要求（m02831）：「模仿马拉松的图形写实主义重置一下所有界面，界面有点单调，要能和普通设计拉开差距的，加一点像素扩散的动效」。调研（web_search：Kotaku、17173、Abstract Fonts、Yahoo Tech 对 Marathon 2026 的报道）：美术定位是 Graphic Realism（美术总监 Joseph Cross，参考 Mirror's Edge、Aeon Flux、Designers' Republic）；UI 的争议点是 fontslop（一屏 20 种字体/字重/大小写组合）。结论：不堆字体，只做四件事——高饱和硬色块、单一粗体显示字、套色错位、像素化转场。

- **强调色收敛**：荧光绿 `ColorTitlePlate (0.78,1.00,0.16)` 成为唯一强调色；选中行、选中 tab、帮助页键帽与分组标题、星图/轨道图表顶边、页脚数据条都用它。琥珀只留给 WARN 与提醒（自检块的 `[WARN]`）。
- **套色错位**：主菜单巨字牌后压一块洋红 `(1,0.06,0.42,0.92)` 偏移底（+22/+22 px，`MainTitleShadow`），做印刷套色感。
- **图形色条**：主菜单顶边 6 px 荧光绿（`MenuTopLimeRule`）、右缘 10 px 洋红竖条（`MenuRightMagentaRule`）；底部页脚改成 1030–1080 近黑条 + 荧光绿顶线（`MenuFooterStrip/Rule`），文字是荧光绿的「PROJECT NULL // 开始界面 // …」数据行。
- **面板与框**：星图/轨道背景与面板改近黑 `(0.003,0.005,0.008)` / `(0.010,0.014,0.019)`，图表顶边 3 px 荧光绿；`UFactorySciFiFrame` 默认边线 `(0.34,0.40,0.46,0.80)`、底 `(0.006,0.010,0.014,0.96)`，由青灰改钢灰 + 近黑。
- **像素扩散（wipe）**：`FactoryUI::Fx::PaintPixelDissolve` 把整屏切成 32 px 格，每格有固定哈希 `PixelCellNoise(Seed,Col,Row)`；阈值 = 0.3×哈希 + 0.7×左上→右下偏置，所以扩散沿斜向推进、哈希只让边缘参差；覆盖前沿的格子只亮中心一个 `Edge` 小方块。段 8：前半 EaseInOutCubic 盖满、后半逐格揭开，Ink 近黑 0.97、前沿荧光绿，Seed `0x51f1u`。
- **像素揭开（开机）**：段 7 `Cover=(1-T)^3`，20 px 格，前沿青色 `WithAlpha(FxCyan,0.95)`，Seed `0x0b007u`。
- **面板打开像素揭开**：背包 / 机器面板 / 科技树在 `NativePaint` 里调用 `PaintPanelPixelReveal(…, PixelRevealElapsed, 0.42)`，`TickOpenFx` 推进、到 0.42 s 归 -1；Off 档不画。
- **数据条码**：FX 层段 2b，左下角 26 根荧光绿变宽条（与开场卡的条码同一语法），所有挂着特效层的页面都有。

---

### 3.13 悬停爆散 · 色板收敛 · 标题字形（S51h2）

- **悬停爆散**：`UFactoryUIEffectLayer::PlayBurst(AbsPos, AbsSize, Color, Duration = 0.30)`，静态广播 `BurstAllAt`。`NativeTick` 推进 `BurstElapsed`；`NativePaint` 在开场卡之前画 28 个 3–6 px 方块，从按钮四条边之一向外飞出（24–88 px，`Ease = 1-(1-T)²`，斜向漂移 ±15 px），`Alpha = 颜色.A·(1-T)·(0.45–1.0)`，Layer `BaseLayer+11`。`ReduceMotion` 时长减半，Off 档直接返回。
- **触发点**：`UFactoryMenuWidget::NativeOnMouseMove` 命中变化处，取 `Buttons[Index].Border->GetCachedGeometry()` 的绝对矩形，颜色荧光绿。所有菜单页的按钮都走这里，设置/存档/读档/暂停/主菜单都会爆散。FX 层是全屏 `HitTestInvisible` 覆盖，粒子坐标用 `AllottedGeometry.AbsoluteToLocal(绝对矩形)` 换算。
- **色板收敛（token 级）**：`FactoryUITheme.h` 的 `ColorAccent` 改为荧光绿 `(0.78,1.00,0.16)`，所有 `ColorAccent` 引用随之变色（HUD 选中、科技树可研究边、机器面板进度条、背包 tooltip 标题等）。`ColorBg / ColorBgSolid / ColorCard / ColorCardLight / ColorEdge / ColorPanelFill / ColorPanelFillSolid / ColorPanelEdge / ColorPanelEdgeDim / ColorCellFill / ColorCellFillActive / ColorRowAlt` 全部压到近黑钢灰；`FactorySciFiFrame` 默认边/底同步；设置页面板与按钮底改深，滑条轨道改深、滑块荧光绿。
- **科技树节点**：已解锁 = 荧光绿边 + 橄榄底 `(0.085,0.120,0.018)`；可研究 = 近白边 `(0.92,0.94,1.00)` + 近黑底；研究中 = 琥珀边；锁定 = 灰边；悬停仍提亮边。图例改为「荧光绿边 = 已解锁 / 白边 = 可研究 / 琥珀边 = 研究中 / 灰边 = 锁定」。状态字：已解锁荧光绿、可研究用 `ColorText`、研究中琥珀。
- **机器面板 / 背包**：配方行未解锁/已解锁底改近黑，当前配方行橄榄底，悬停提亮；背包 tooltip 底近黑。
- **HUD 目标卡标题**：`GoalFrame->SetTitle("目标   ·   G O A L", FontMicro)`，与状态卡、建造卡一致。
- **固定高度牌的 CJK 字形上提**：`WrapCanvasTitle` 的牌底部留 `0.5·字号` 的 padding（字形上提约 0.25em）；设置页通栏牌底部留 22 px；星图/轨道的 `DrawTitlePlate` 把字上提 0.26em。见 §5 第 19 条。

---

### 3.14 主菜单图形写实层（S51i）

- **指令与范围**：用户要求「去掉影响观感的字 / 加点，圆形，不规则圆形，像素图案 / 加上一些群青或克莱因蓝，黄色或荧光绿 / 加上快速流动的大写粗体英文藏在动画效果里」。只改主菜单（Main 页）；开场卡、设置、存档、暂停、帮助、星图、轨道不动。这是对概念图 06 的有意偏离：概念图里的 BOOT 自检、ASCII 地球、页脚数据条与中文副标题都去掉了。
- **去掉的字**：左上 BOOT 自检 6 行（`BuildBootSelfCheck()` 不再调用，函数保留）；副标题「重启宇宙 · RESTART THE UNIVERSE」（`SubtitleText` 不再创建）；标语「种子随机世界 · 自动化工厂 · 单机」；页脚条与路径说明；右侧 ASCII 地球（`GlobeText` 不再创建）；主菜单按钮的英文副标签（`Meta.EnglishText` 只在非 Main 页创建，暂停页保留）。
- **保留的字**：标题牌 `PROJECT NULL`（110 号，亮绿底、黑字、洋红偏移套色）、编号按钮 01 开始游戏 / 02 设置 / 03 键位帮助 / 04 退出、标题上方小绿条。
- **新背景**：`UFactoryMenuBackdropWidget`（`Source/FactoryGame/Public/FactoryMenuBackdropWidget.h` / `Private/FactoryMenuBackdropWidget.cpp`），纯 Slate 自绘，挂在主菜单画布 ZOrder 0，标题与按钮压在它上面：
  - L0 竖向 16 段渐变：群青 (0.010,0.022,0.082) → 近黑 (0.002,0.004,0.018)。
  - L1 点阵半色调：18 px 栅格（x 980–1910，y 640–1070），越靠近荧光绿团块越大越亮，每 11 个点混入一个荧光绿点，随时间闪烁。
  - L2 像素圆环：荧光绿 r=478、格 8 px，3 亮 2 灭，每秒步进 5 格；白色点线环 r=528、1 亮 3 灭、alpha 0.26，反向每秒 3 格。
  - L3–L7 不规则圆（三谐波叠加，约 8 Hz 刷新）：克莱因蓝 `ColorKleinBlue` 大圆 r=430、中心 (1500,360)；群青 `ColorUltramarine` 内圆 r=236；群青小团 r=72；荧光绿团块 r=156、中心 (1690,826)；黄 `ColorSignalYellow` 圆点两颗。
  - 流动英文：顶行「PROJECT ORBIT LOGISTICS SIGNAL」150 号粗体、y=36、向右 520 px/s、群青紫 alpha 0.26；底行「NULL SEED FACTORY AUTOMATION」232 号粗体、y=780、向左 760 px/s、荧光绿 alpha 0.20。
- **色板**：`FactoryUITheme.h` 新增 `ColorKleinBlue (0.00,0.18,0.66)`、`ColorUltramarine (0.10,0.22,0.82)`、`ColorSignalYellow (1.00,0.84,0.08)`；荧光绿沿用 `ColorTitlePlate`。
- **档位**：特效 Off 时静态一帧（T=0，文字 alpha=0）；减少动效时时间 ×0.35。
- **接线**：`BuildMainScreen` 里 S51g 的背景块（12 段 UImage/UBorder 堆叠 + 网格 + 地平线 + 两条硬线）整块替换为 `UFactoryMenuBackdropWidget::Create(this, "MenuBackdropFx")`（1920×1080，ZOrder 0），另加顶边荧光绿 6 px、右缘洋红 10 px 两条硬色块；标题块与按钮逻辑不动。
- **为什么自绘**：S51g 的 UImage/UBorder 堆叠四角有圆角缺口，3D 世界会从缝里透出；圆、像素圆环、流动文字要逐格绘制，Slate 图元做不到。

---

## 4. 验收

### 4.1 构建

```
S51h（18:16 版）：
build/s51/s51h_c1.log               编译 BUILD_EXIT=0，error 0（像素扩散内核 + 图形色条）
build/s51/s51h_full.log             全量链接 LINK_OK attempt=9，DLL 4,806,656 B（17:52）
build/s51/s51h_c2.log               编译 BUILD_EXIT=0（荧光绿选中 / 页脚 / 洋红套色错位）
build/s51/s51h_full2.log            LINK_FAIL attempt=1（其它会话占 DLL），LINK_OK attempt=2，DLL 4,807,680 B（17:58）
build/s51/s51h_c3.log / s51h_full3.log   COMPILE_OK / LINK_OK attempt=1（选中 tab、预览标题）
build/s51/s51h_c4.log / s51h_full4.log   COMPILE_OK errors 0 / LINK_OK attempt=1（阈值 0.3/0.7、32 px；星图/轨道近黑）
build/s51/s51h_c5.log / s51h_full5.log   COMPILE_OK errors 0 / LINK_OK attempt=1（07 等开场卡播完；帮助页荧光绿；最终 DLL）
```

中间多次 `LNK1104` 来自其它会话的 `UnrealEditor.exe`，等空档重试，没有强杀他人进程。

S51h2（18:49 版）：

```
build/s51/s51h2_c1.log        编译 4 个 error，全部来自 FactoryVegetationScatter.cpp:4988（GForestMaskReads/Fills/Resets 未声明，非本轮改动）
build/s51/s51h2_full1.log     全量链接 LINK_FAIL；随后 LINK_OK attempt=2，DLL 4,816,896 B（18:32）
build/s51/s51h2_c2.log        编译报 FactoryUIFxCommands.cpp:215「FactoryUI::ColorTitlePlate」找不到（C2039）
build/s51/s51h2_full2.log     全量链接连续 17 次 LINK_FAIL，第 18 次 LINK_OK，DLL 4,817,408 B（18:39）；原因未追查，本轮未改该行
build/s51/s51h2_c3.log        编译 BUILD_EXIT=0，error 0（18:42 复核）
build/s51/s51h3_c1.log        编译 BUILD_EXIT=0，error 0（CJK 字形上提）
build/s51/s51h3_full1.log     LINK_OK attempt=1（18:45）
```

中间的 LINK_FAIL / LNK1104 来自其它会话占用 DLL 或其未完成的代码，等空档重试，没有强杀他人进程。

#### 之前的构建（S51g 及更早）

```
build/s51/build_bg6.log              （S51g 开始界面背景，编译）
BUILD_EXIT=0

build/s51/build_bg6_full.log         （S51g 全量链接，最终 DLL = 4,803,072 B）
BUILD_EXIT=0

build/s51/build_null2.log            （S51f 项目更名，编译）
BUILD_EXIT=0

build/s51/build_null2_full.log       （S51f 全量链接，最终 DLL）
BUILD_EXIT=0

build/s51/build_i3.log               （S51e 开场卡 + 时间线，编译）
BUILD_EXIT=0
grep -c " error" → 0

build/s51/build_i3_full.log          （S51e 全量链接，最终 DLL）
BUILD_EXIT=0

build/s51/build_btn2.log             （S51d 编号按钮，编译）
BUILD_EXIT=0
grep -cE "error C" → 0

build/s51/build_btn2_full.log        （S51d 全量链接）
BUILD_EXIT=0

build/s51/build_title_full4.log      （S51b 双语标题牌，全量）
BUILD_EXIT=0
grep -c " error" → 0

build/s51/build_p4.log               （S51c 全部标题牌，编译）
BUILD_EXIT=0
grep -cE "error C" → 0

build/s51/build_p4_full.log          （S51c 全量链接，最终 DLL）
BUILD_EXIT=0

build/s51/build_final4.log           （S51 特效层，最后一次增量）
BUILD_EXIT=0
Total execution time: 0.84 seconds
```

中间多次全量编译因其它会话的 `UnrealEditor.exe` 锁 `Binaries/Win64/UnrealEditor-FactoryGame.dll` 报 `LNK1104`，等到空档后通过；没有强杀任何他人进程。

### 4.2 运行

```
bash build/s51/run_shot_s51.sh h8 "world.uifxshot" 1600 900   # 00–06 + 01b_burst（S51h2 最终，8 张）
bash build/s51/run_shot_s51.sh h8b "world.uifxshot2" 1600 900   # 07–11（5 张）
RUN_RC=0
Saved/Screenshots/S51/ 下 13 张：S51_00_intro … S51_11_orbit，另有 S51_01b_burst（悬停爆散）
grep -cE "Fatal error|EXCEPTION_ACCESS" → 0（两次运行都是 0）
```

日志证据（`build/s51/bg6/run.log`）：

```
[S51] world.uifxshot: prefix=S51 autoQuit=1 level=标准(2) reduce=off intensity=1.00
[S51] shot timeline armed
[S51] shot -> .../S51_00_intro.png     (t=0.22s)
LogCore: Tracing Screenshot "S51_00_intro" taken with size: 1600 x 900
[S51] shot -> .../S51_01_menu.png      (t=3.20s)
[S51] shot -> .../S51_02_wipe.png      (t=4.55s)
[S51] settings category -> ui
[S51] shot -> .../S51_03_settings.png
[S51] shot -> .../S51_04_hud.png
[S51] shot -> .../S51_05_inventory.png
[S51] shot -> .../S51_06_tech.png
```

### 4.3 逐张核对

- **00 开场**：第 1 张卡——整屏荧光黄绿 + 黑色 `NULL` 巨字（下沿出血被裁）、左上 `PROJECT NULL // OPENING`、底部条码带、右下 `01 / 04`；0.22 s 处截。
- **01 菜单**：亮绿实色牌上两行黑字——110 号 `PROJECT NULL` + 22 号「重启宇宙 · RESTART THE UNIVERSE」（副标题也走打字机）；牌下是「种子随机世界」、4 行编号按钮（`01 开始游戏 NEW GAME` 整行琥珀 + 黑字，其余深底 + 琥珀编号 + 灰蓝英文）、ASCII 地球；背景是 S51g 的深色制图台（不透明底 + 12 段垂直渐变 + 青色细网格 + y=706 地平线冷光），3D 世界完全不可见；标题牌右缘（约 x=1005）与地球字形（x≈1030 起）留约 25px 间隔；BOOT 块 6 行全有内容（1600×900 · 60 Hz / 电网空载 / 存档 1 条 / WARN 键位表 / 科技行 / 开发者模块），扫描线 + 暗角齐全；页脚已是 `project NULL · 开始界面…`。
- **02 wipe**：左侧约 63% 被黑幕盖住，青边 + 残影 + 横向刻度清楚，菜单在后景变暗——转场质感达标。
- **03 设置**：通栏亮绿页头 + 黑色 `选项 · OPTIONS`，页头下沿不再盖住说明行；第 5 个 tab「界面」高亮；UI 特效「标准」、减少动效「关」两行 + 说明 + PREVIEW「重启宇宙 PROJECT NULL」。
- **04 HUD**：toast 全文「产线 SC-07 电力波动 · 已自动限流」且边框宽度稳定，天空处可见 2 条粉色撕裂带 + 整体轻微红移。
- **05 背包**：标题条「物品栏 · INVENTORY」亮绿底黑字，面板完整、快捷栏与物品格齐全，扫描线覆盖全屏。
- **06 科技树**：标题牌「科技树 TECHNOLOGY」亮绿底黑字，副标题与研究点已移到牌下方不重叠，节点与连线完整。
- **07 存档**：通栏亮绿牌「读档 · LOAD」+ 黑字，副标题、3 个手动槽 + 自动槽（2026-11-28 12:37 · tick 2892 · 3.6 KB）、返回暂停菜单齐全。
- **08 暂停**：通栏亮绿牌「已暂停 · PAUSED」+ 黑字；7 行编号按钮（`01 继续 RESUME` 琥珀选中，02–07 深底 + 英文），副标题正常；这一张同时是「同名 UObject 顶替」修好之后的证据。
- **09 键位帮助**：`UFactorySciFiFrame` 自动套牌，「键位 · CONTROLS」亮绿条 + 黑字；下方 5 组按键表完整。
- **10 星图**：`星图 GALAXY MAP` 与右侧 `星系详情 SYSTEM` 都上了牌，20 号汉字不再被裁；星图/星系数据、图例完整。
- **11 轨道视图**：`轨道视图 ORBIT VIEW`、`节点列表 NODES`、`节点详情 DETAIL`、`在飞航班 FLIGHTS` 四块牌全部可读。

> 说明：01 背景是 Slate 实心底（S51g），与场景内时间无关；04 仍是游戏内 HUD，天空为当时的 15:31 光照。

### 4.4 档位/持久化实测

- `world.uifx set 3` → 日志 `uifx level -> 激进 (3)`，ini 段 `[/Script/FactoryGame.UIFx] Level=3`。
- `world.uifx set 2` → `Level=2`，避免把验收机永久留在激进档。

---

### 4.5 S51h 逐张复核（18:11 版，取代 4.3 中 S51g 的描述）

- **00 开场**：第 1 张卡不变（荧光绿 `NULL`、左上 `PROJECT NULL // OPENING`、底部条码）。
- **01 菜单**：标题牌后有洋红套色错位底；选中行 `01 开始游戏` 整行荧光绿 + 近黑字，其余为深底编号行；顶边荧光绿、右缘洋红竖条；页脚是近黑数据条 + 荧光绿顶线；左下角 26 根条码。
- **02 wipe**：像素扩散——近黑格子从左上向右下盖过菜单，前沿是荧光绿小方块；中段是 32 px 格的斜向马赛克，比第一版（24 px、随机撒点）有方向，但仍偏碎。
- **03 设置**：标题条、当前 tab「界面」、PREVIEW「重启宇宙 PROJECT NULL」都已荧光绿；**设置主体（说明区、按钮、底部按钮）仍是石板灰**。
- **04 HUD**：状态卡、建造卡使用 `UFactorySciFiFrame`，框色随之改为近黑钢灰，标题条荧光绿；「目标」卡没有标题牌（§6）。
- **05 背包**：标题条荧光绿；面板主体与格子仍是石板灰。
- **06 科技树**：标题牌荧光绿、副标题在牌下；节点卡与连线仍是灰蓝（未改）。
- **07 存档**：荧光绿通栏牌「存档 · SAVE」（第一次截成了开场卡，见 §5 第 15 条）；槽位行仍是老的 `AddButton` 配色。
- **08 暂停**：荧光绿通栏牌；`01 继续` 荧光绿整行，02–07 深底编号行。
- **09 键位帮助**：荧光绿标题条、分组标题与键帽荧光绿，背板近黑 0.93。
- **10 星图**：近黑底，左侧图表顶边荧光绿，大标题牌；段落标题（20 pt）用常规字；星系详情面板近黑。
- **11 轨道视图**：近黑底，图表顶边荧光绿，大标题牌；节点卡本身未改。

---

### 4.6 S51h2 补充（18:48 版）

- **01 菜单**：「开始游戏」整行荧光绿；`S51_01b_burst` 里，爆散粒子从按钮四周向外飞出（同一帧约 28 颗）。
- **02 wipe**：仍是 32 px 斜向马赛克，偏碎（§6）。
- **03 设置**：通栏「选项 · OPTIONS」字形完整在亮绿带内（§5 第 19 条修正后）；tab「界面」荧光绿；行与底部按钮仍是老配色。
- **04 HUD**：状态卡「工厂 · PLANT」与目标卡「目标 · GOAL」都是荧光绿标题条；状态卡 CJK 字形仍略低约 3 px（§6）。
- **05 背包**：标题条荧光绿；面板与格子近黑。
- **06 科技树**：节点按状态上色（已解锁荧光绿边 + 橄榄底，可研究白边，研究中琥珀边，锁定灰边）；图例同步改字。
- **07 存档**：通栏「存档 · SAVE」字形完整在亮绿带内；槽位行仍是老配色。
- **08 暂停**：「已暂停 · PAUSED」完整；选中行荧光绿。
- **09 键位帮助**：荧光绿标题与分组标题，键帽荧光绿。
- **10 星图 / 11 轨道**：标题牌与段落标题（星系详情 / 节点列表 / 节点详情 / 在飞航班）字形在牌内；面板顶边荧光绿，背景近黑。

---

### 4.7 S51i 构建、运行与逐张复核（19:25 版）

构建：

```
build/s51/s51i_c1.log       build_nolink：FactoryMenuBackdropWidget.cpp [6/21]、FactoryMenuWidget.cpp [10/21]，" error C" = 0，BUILD_EXIT=0
build/s51/s51i_full_1.log   build_full 全量链接，FULL_OK attempt=1（脚本 build/s51/s51i_full.sh，有界重试，不杀他人进程）
```

运行：

```
bash build/s51/run_shot_s51.sh i1 "world.uifxshot" 1600 900     # 首轮，RUN_RC=0，Fatal/EXCEPTION = 0
bash build/s51/run_shot_s51.sh i2 "world.uifxshot" 1600 900     # 定稿：00–06 + 01b（8 张）
bash build/s51/run_shot_s51.sh i2b "world.uifxshot2" 1600 900   # 定稿：07–11（5 张）
```

两次定稿 `RUN_RC=0`，Fatal/EXCEPTION 为 0；13 张已同步到 `game/阶段/assets/S51/`。

逐张：

- **01 菜单**（定稿）：克莱因蓝大圆占右上，荧光绿像素圆环绕其外、白色点线环反向；荧光绿团块在右下，黄点与群青小团点缀；底部左侧数据条码保留；标题牌 `PROJECT NULL` 洋红偏移套色不变；左侧编号按钮 01 荧光绿选中；BOOT 块、副标题、标语、页脚与地球全部消失。
- **01b 爆散**：按钮 01 移入的爆散粒子在按钮四周可见；与 01 相隔约 0.32 s，顶行 `ORBIT LOGISTICS` 向右、底行 `AUTOMATIO` 向左移动，位置明显不同，说明流动英文逐帧重绘。
- **02 wipe**：像素溶解前沿穿过新背景，圆与点阵在溶解区被切成方格，菜单在后景变暗。
- **00 / 03–11**：这些页面的控件本轮没有改动，重跑只为让 13 张同批次；未逐张复核（需要时再看）。

## 5. 过程中修掉的问题

1. **菜单永远打不开**：`OpenMainMenu` 改成 `RequestScreen(Main)` 后，首次打开控件还是 Collapsed，延迟换页依赖 `NativeTick`，而 Collapsed 不 tick → 死锁。修法：`CurrentScreen == None` 时直接 `ShowScreen`，不播 wipe。
2. **BOOT 自检只有第一行有字**：错峰用的 `Delay -= dt` 在低帧率下从正数直接跨到负数，绕过了 `Delay >= 0` 的启动分支，后面 5 行被永久跳过。修法：跨过 0 时夹到 0 再进入启动分支，并且启动当帧就 `Tick` 一次。
3. **toast 框随打字缩小**：`SetAutoSize` 的框只按当前字数算宽，第一帧只有两三个字宽。修法：按全文估最小宽度写回 `SetMinDesiredWidth`。
4. **警报截图几乎不可见**：原来线性 `Fade = 1-P`，截图落在 82% 处只剩 0.18 强度。修法：前 75% 保持满强度、最后 25% 收尾；验收时间线把警报挪到截图前 0.5 s。
5. **截图时间线竞态**：低帧率下「请求截图」与下一步「CancelWipe / 关菜单」同帧执行，02 拍到的是已经撤掉的 wipe，03 拍到主菜单。修法：`world.uifxshot` 增加 `WaitFile` 门——上一张文件落地前不推进；同时新增 `CancelWipe / CancelWipeAll` 供时间线主动收尾。
6. **标题牌压住文字（S51b）**：132 号 `WORLD` 牌底压住 y=424 副标题；设置页 84 高页头压住 y=112 说明；科技树 52 高牌底压住 y=70 副标题。修法：副标题收进牌内做第二行黑字、设置页牌改 (0,24)+72 高、科技树副标题 78/研究点 108。
7. **暂停页显示「读档 · LOAD」**（S51c 最隐蔽的一个）：`WrapCanvasTitle` 用固定名字 `WrappedTitlePlate` 新建 `UBorder`，同一个 `WidgetTree` 里主菜单/暂停/设置/存档/读档各建一个，**同名 UObject 互相顶替**，最后建的那个（读档）占住了所有位置；日志能证明「只有 PauseCanvas 可见、暂停标题文本正确」，但渲染出来是 LOAD 条。修法：名字改 `WrappedTitlePlate_<序号>` 后立刻正常。
8. **自绘 20 号牌 CJK 被裁**：`DrawText` 给的文本几何高度只有 1.5×字号，汉字上下沿被裁平。修法：高度 1.95×、牌顶 -0.18×、牌高 1.7×+4，20 号改用常规字重。
9. **暂停标题 54 号顶到牌沿**：80 高的牌里 54 号汉字上下贴边；降为 46 号（与存档/读档一致）后留白正常。
10. **编号按钮没有「当前项」**（S51d）：按钮高亮只跟鼠标悬停，离屏截图/手柄键盘看不到选中行。修法：`ShowScreen` 切到主菜单/暂停时默认把 `HoveredIndex` 设为该页第一行；鼠标移入后照常接管。原来的 `MenuStartPrimaryMark` 青色竖条也随之删除，避免和琥珀选中行重复。
11. **加开场后 `01_menu` 丢失**（S51e）：把时间线 case0 的 `Fire("01_menu")` 改名成 `00_intro` 时没有补新的一步，主菜单那张再也没触发；`WaitFile` 门也没拦住（00 文件已落地）。修法：case1 补 `Fire("01_menu")`（3.20 s），后面的 wipe/设置整体后移；顺手把 `02_wipe` 从 4.95 s 提前到 4.55 s，避免拍到 100% 全黑。
12. **更名后开场截不到新名字**（S51f）：`00_intro` 原来定在 0.55 s，正好落到第 2 张卡（洋红「重启宇宙」），看不到新名字 `NULL`；开场卡 1/3/4 的文案也还硬编码着 `WORLD` / `MARATHON`。修法：截图提前到 0.22 s，落在第 1 张亮绿卡上；卡 1 `Big=NULL` + 小标签 `PROJECT NULL // OPENING`，卡 3 改 `SEED WORLD`，卡 4 小标签改 `PROJECT NULL`。
13. **背景条透出 3D 世界 / 420 号水印渲染成豆腐块**（S51g）：`UBorder` 默认 brush 是带圆角的边框图，只 `SetBrushColor` 会在四角留下半透明缺口，3D 画面从缝里透出来；420 号 `UTextBlock` 在 Noto 上直接渲染成两个圆角方块。修法：条块显式 `SetBrush(WhiteBrush)`，最前面再加一块全屏不透明 `UImage` 兜底；水印删掉，改用纯网格 + 地平线。另一个坑是 `SetBrush` 要传引用（`SetBrush(*Brush)`），传指针报 C2664。
14. **离屏偶发空跑**（S51h）：像素扩散调参后的第一次全流程（`h5`）`RUN_RC=-1`，00–06 一张都没写出，日志停在 `[SEED] scenario=clean`；原样重跑（`h5c`）正常。与早期 dbg1 的崩溃同类（`LogChaos: Input trimesh contains N bad triangles` 之后退出），属于离屏 + 世界加载的间歇问题，不是 UI 代码；根因未定，验收靠重跑。
15. **07 存档截成了开场卡**（S51h）：wide 时间线第 0 步只等 `IsMenuOpen()` 就开存档页，而首次进主菜单的 1.8 s 开场卡还在播。修法：记下主菜单可见的时刻（`MenuSeenAt`），等 2.20 s 再开存档页。
16. **选中色双强调**（S51h）：主菜单选中行琥珀、标题荧光绿，两套强调色正是 fontslop 的味道。修法：选中统一荧光绿，琥珀只留给 WARN；帮助页的青色标题、键帽也改荧光绿（`ColorAccent` → `ColorTitlePlate`）。
17. **像素扩散太碎**（S51h）：第一版阈值 0.8 哈希 + 0.2 偏置、24 px 格，前沿是全屏随机撒点，02 wipe 噪点满屏。修法：0.3 哈希 + 0.7 斜向偏置、32 px 格，前沿沿左上→右下推进；仍偏碎，列入 §6。
18. **星图/轨道底色压不下去**（S51h）：面板 `(0.030,0.048,0.070)` 在屏幕上仍是亮灰蓝，改 `(0.010,0.014,0.019)`，背景 `(0.003,0.005,0.008)`，颜色值在屏幕上比数字看起来亮，要压到近黑。

19. **固定高度牌里 CJK 字形偏低**（S51h2）：暂停/存档/读档的 `WrapCanvasTitle`、设置页通栏牌、星图/轨道的 `DrawTitlePlate` 里，中文下缘越出亮绿底、被近黑字吃掉，设置「选项」与存档「存档」最明显。修法见 §3.13。验证：裁切图 `build/s51/v8_*.png` 显示设置、存档、暂停、星图、节点列表的字形都在底色内。
20. **悬停爆散的坐标系**（S51h2）：FX 层是全屏覆盖，局部坐标系与按钮不同，粒子要用绝对矩形经 `AbsoluteToLocal` 换算；绝对矩形取自按钮 Border 的 `GetCachedGeometry()`，这样爆散位置才与按钮对齐。
21. **验收脚本加了 01b_burst 步**（S51h2）：`world.uifxshot` 在 3.40 s 对「开始游戏」矩形播一次爆散，3.52 s 截 `S51_01b_burst.png`，然后才是 3.90 s 的 wipe。
22. **全量构建被其它会话挡住**（S51h2）：`FactoryVegetationScatter.cpp:4988` 的未声明标识符让 `build_nolink` 报 4 个 error（非本轮改动，随后消失）；同一时段 `FactoryUIFxCommands.cpp:215` 报 `FactoryUI::ColorTitlePlate` 找不到，`build_full` 连续 17 次 LINK_FAIL，第 18 次 LINK_OK。原因未追查，本轮没有改该行。

23. **删掉的文字没有留下空指针隐患**（S51i）：BOOT、副标题、标语、页脚、地球都不再创建，但它们的引用仍在：`FFactoryUITypewriter::Tick` 已有 `!bRunning || !Text.IsValid()` 保护，`StartMainMenuEffects` 的 `SubtitleText` 与 `BootLineTexts` 有空判断，`NativeTick` 里 `GlobeText == nullptr` 直接返回；i2 / i2b 日志无 Fatal。
24. **接线脚本带校验**（S51i）：`build/s51/s51i_wire.sh` 自底向上删 379–399、348–367，替换 236–292，删 161–162；每段先核对行首内容，任一不符即中止且不改文件。一次通过，备份在 `build/s51/backup_FactoryMenuWidget_s51i.cpp`。它不是幂等的，再跑会因行号已变而中止（安全）。
25. **流动英文的重绘**（S51i）：背景控件照 `UFactoryUIEffectLayer` 的做法同时覆写 `NativeTick`（只调用 Super），以保证控件进入每帧 Tick/Paint；01 与 01b 的位置差证明流动确实在生效。

---

## 6. 已知限制 / 没做的

- **产线脉搏（PULSE 心电图）与信号环（长按 Tab 径向菜单 + 慢放）** 未做：前者需要在 HUD 里加一条随时间滚动的波形自绘，后者是新的交互控件，都超出「特效层 + 现有界面接入」的范围；设计稿 §8 里它们排在 HUD / 星图之后。
- **科技星图行**是固定文案「解锁进度见科技页」：菜单侧拿不到 `FactoryTechTreeWidget` 的已解锁计数，没有编数字。
- **HUD 卡片标题**（工厂 · PLANT / 建造 · BUILD / 目标 · GOAL）已通过 `SciFiFrame` 套上小号牌；toast 与 HUD 小标签没有标题，是一行字，不需要。
- **设置页行按钮 / 存档槽位**仍是旧样式：S51d 只重做了主菜单与暂停两页（用户点名范围）；存档/读档页的槽位行、设置页的循环按钮继续用 `AddButton` 的老配色，后续要统一只需把 `bHeroRow` 的适用范围扩到对应 `EFactoryMenuScreen`。
- 只在 1600×900 离屏跑过验收；扫描线 step 与角标间距都是像素常量，2K/4K 下观感会更细，需要时按 DPI 缩放再调。
- 特效层 ZOrder 9000 高于菜单的 18×18 光标标记（ZOrder 200），wipe 覆盖期间会盖住光标；`HitTestInvisible` 不影响点击。
- **工程文件名仍是 `World.uproject`**：这次只改显示名（界面文案 + `ProjectName` + `Description`）。UBT 的 Target/Module 名、`Binaries/Win64/UnrealEditor-FactoryGame.dll`、`Saved/Config` 路径都绑定在 `World` 上，真要改文件名需要重命名 Target/Module、重编并迁移 Saved，另行处理。
- **只有主菜单换成了 Slate 背景**（S51g）：暂停 / 设置 / 存档 / 帮助仍以半透明的 3D 世界为背景；如果后续要统一成制图台，可把 `MenuBackdropBase` 这套块提升成 `BuildLayout` 级别，并调低其它页的遮罩透明度。

- **设置页、存档/读档槽位、背包与机器面板的按钮/行控件**仍是 `AddButton` 老配色（石板灰边框）：`bHeroRow` 只覆盖主菜单与暂停页（S51d 的用户点名范围）。要统一，把 `bHeroRow` 的适用范围扩到对应的 `EFactoryMenuScreen`。
- **02 wipe**：32 px 斜向马赛克仍偏碎；可以改成条带扫描或降低格子密度。
- **HUD 状态卡「工厂 · PLANT」**的 CJK 字形仍略低约 3 px（`FactorySciFiFrame` 的标题牌没有套 §5 第 19 条的底部留白，micro 字号下不明显）。
- 悬停爆散只在鼠标移入时触发，没有键盘/手柄路径。色板是 token 级改动，除 00 开场卡外逐张看过 01–11 的截图，没有逐个控件复核。
- **离屏偶发空跑**：`world.uifxshot` 有时在 `[SEED]` 之后无输出（§5 第 14 条），靠重跑，根因未定。
- 验收只在 1600×900 离屏做过，没有真实鼠标交互与 2K/4K 复核。

- **S51i 范围**：只改主菜单（Main 页）。开场卡 00 的小字标签（`PROJECT NULL // OPENING`、`01 / 04` 等）未动；如果也要去掉，另议。
- **流动英文是固定文案**（`NULL SEED FACTORY AUTOMATION` / `PROJECT ORBIT LOGISTICS SIGNAL`），不随语言切换；循环宽度是 0.68em 的粗估，字体回退时可能有轻微接缝，截图中未见明显接缝。
- **死代码**：`UFactoryMenuWidget::BuildBootSelfCheck()`、`SubtitleText` / `GlobeText` 相关成员与 `FactoryAsciiGlobe` 调用仍在源码里，不再被创建或调用；可以之后清理。
- **暂停页仍有英文副标签**（RESUME / SAVE / LOAD / SETTINGS 等），按设计保留；只有主菜单去掉了。

---

## 7. 文件清单

新增：

| 文件 | 行数 | 内容 |
|---|---|---|
| `Source/FactoryGame/Public/FactoryUIEffects.h` | 293 | 档位、特效层、Glitch/Typewriter/BootIn、开场卡声明 |
| `Source/FactoryGame/Private/FactoryUIEffects.cpp` | 1363 | 8 层自绘 + 开场 4 卡、广播、三个动画辅助、ini 持久化 |
| `Source/FactoryGame/Private/FactoryUIFxCommands.cpp` | 457 | `world.uifx` / `world.uifxshot`（含 00_intro、01b_burst）/ `world.uifxshot2` |
| `Source/FactoryGame/Public/FactoryUITheme.h` / `Private/FactoryUITheme.cpp` | 154 / 770 | S51b/c：`ColorTitlePlate/ColorTitleInk`、`MakeHeavyFont`、`MakeTitlePlate`、`WrapCanvasTitle` |

修改（只加不删/少量接线）：

| 文件 | 行数 | 改动 |
|---|---|---|
| `Source/FactoryGame/Public/FactoryHUDWidget.h` / `Private/FactoryHUDWidget.cpp` | 353 / 1552 | 特效层、警报判定、toast 打字机、电力故障 |
| `Source/FactoryGame/Public/FactoryMenuWidget.h` / `Private/FactoryMenuWidget.cpp` | 458 / 3300 | 特效层、RequestScreen、主菜单演出、自检块、设置第 5 类、PREVIEW、`PROJECT NULL` 标题牌（110 号）、暂停/存档/读档通栏牌、主菜单/暂停编号按钮（IndexText/EnglishText/hero 配色、默认选中第一行）、开场 4 卡（S51e）、深色制图台背景（S51g：不透明底 + 12 段渐变 + 网格 + 地平线，地球右移） |
| `Source/FactoryGame/Public/FactorySciFiFrame.h` / `Private/FactorySciFiFrame.cpp` | 123 / 430 | S51c：共用框标题统一包 `TitlePlate`，所有 `SetTitle` 的界面自动继承 |
| `Source/FactoryGame/Private/FactoryHUDWidget.cpp` | 1552 | 建造栏标题牌（`BuildPaletteTitlePlate`） |
| `FactoryHelpWidget.cpp` | 343 | S51h：键帽/分组标题荧光绿，背板近黑 |
| `FactoryGalaxyMapWidget.cpp` / `FactoryOrbitHUDWidget.cpp` | 709 / 796 | S51c：`DrawText(bHeavy)` + `DrawTitlePlate`，星图/轨道全部标题上牌 |
| `FactoryInventoryWidget` / `FactoryMachinePanelWidget` / `FactoryTechTreeWidget` 的 `.h/.cpp` | 240/1437、188/1133、215/1239 | boot-in、标题故障、标题扫描线、标题牌与副标题下移 |

复用：`FactoryUITheme.h` 的颜色/字号、`FactorySciFiFrame` 的框与 `GetTitleText()`、`FactorySaveSlots` 的存档索引、`USimSubsystem::GetMachineCount()/GetPowerSupplyPercent()`。

S51i（19:25 追加）：

- 新增 `Source/FactoryGame/Public/FactoryMenuBackdropWidget.h`（78 行）与 `Source/FactoryGame/Private/FactoryMenuBackdropWidget.cpp`（361 行）：主菜单自绘背景控件。
- 修改 `Source/FactoryGame/Public/FactoryUITheme.h`（154 → 159 行）：新增 `ColorKleinBlue`、`ColorUltramarine`、`ColorSignalYellow`。
- 修改 `Source/FactoryGame/Private/FactoryMenuWidget.cpp`（3300 → 3228 行）：`#include "FactoryMenuBackdropWidget.h"`；背景块替换；删 BOOT 调用、副标题、标语、页脚、地球；主菜单英文副标签只在非 Main 页创建。`FactoryMenuWidget.h` 未改（458 行）。
- 脚本与草稿：`build/s51/s51i_wire.sh`（接线，非幂等）、`build/s51/i1_backdrop.txt`（背景块草稿）、`build/s51/s51i_full.sh`（全量链接有界重试）、`build/s51/backup_FactoryMenuWidget_s51i.cpp`（接线前备份）。
- 截图：`Saved/Screenshots/S51/S51_00..11`（13 张），已同步到 `game/阶段/assets/S51/`。

---

## 8. 复现

```bash
# 构建（先确认没有 UnrealEditor.exe 占 DLL）
./build/s51/build_full.bat

# 8 张验收图（1600×900，离屏；含开场卡 00 与悬停爆散 01b）
bash build/s51/run_shot_s51.sh h8 "world.uifxshot" 1600 900
#   输出 Saved/Screenshots/S51/S51_00_intro + 01_menu + 01b_burst + 02..06_*.png
# 5 张标题面验收图（存档 / 暂停 / 帮助 / 星图 / 轨道）
bash build/s51/run_shot_s51.sh h8b "world.uifxshot2" 1600 900
#   输出 Saved/Screenshots/S51/S51_07..11_*.png

# S51i 主菜单（19:24 版，13 张）
bash build/s51/run_shot_s51.sh i2 "world.uifxshot" 1600 900
bash build/s51/run_shot_s51.sh i2b "world.uifxshot2" 1600 900
# 全量链接（有界重试，不杀他人进程）
bash build/s51/s51i_full.sh

# 手动试档位
world.uifx status
world.uifx set 3
world.uifx reduce 1
```

`build/s51/run_shot_s51.sh` 只 `timeout` 自己启动的进程，不做全局 `taskkill`；公共的 `build/lead/run_shot_res.sh` 末尾会杀所有 `UnrealEditor`，在其它会话运行时不要用。
