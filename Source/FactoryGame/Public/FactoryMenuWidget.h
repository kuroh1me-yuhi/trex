// world - S10.4 菜单系统：主菜单 / 暂停菜单 / 设置面板。
//
// 一个 UUserWidget 里放三个全屏 Canvas 页（主菜单、暂停、设置），按需显示：
//   - 主菜单：启动带 -menu 时打开；「继续」读最近快速存档；新游戏/参考工厂/战斗
//     新游戏（种子随机世界的 Clean 开局）；设置；退出。
//   - 暂停菜单：游戏内 Esc 打开，SetGamePaused(true)；继续/保存(K)/读档(L)/
//     设置/回主菜单/退出。暂停时 HUD 仍由 Slate 显示（本 widget ZOrder 10，HUD 0）。
//   - 设置：窗口模式/分辨率/画质档/主音量，写 GameUserSettings 并持久化。
//
// 点击命中与 S10.2 科技树同一条路径：NativeOnMouseButtonDown →
// HandleClickAtScreenPosition（面板几何 + 1920×1080 设计坐标），无头/验收命令
// 也能用按钮中心调用同一函数，见 world.menushot / world.menutest。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Camera/CameraActor.h"
#include "Containers/Ticker.h"
#include "Framework/Text/TextLayout.h"

#include "FactorySaveSlots.h"
#include "FactorySettings.h"
// S51：UI 特效内核（全屏特效层 / 标题故障 / 打字机）。这里要放值成员
// （FFactoryUIGlitchText / FFactoryUITypewriter），所以必须带完整定义，不只是前向声明。
#include "FactoryUIEffects.h"

#include "FactoryMenuWidget.generated.h"

class UBorder;
class UCanvasPanel;
class UCanvasPanelSlot;
class UTextBlock;
/** S51：全屏 UI 特效层（按需求已停用绘制，仅保留空壳接口）。由 FactoryUIEffects.h 提供定义。 */
class UFactoryUIEffectLayer;

UENUM()
enum class EFactoryMenuScreen : uint8
{
	None = 0,
	Main = 1,
	Pause = 2,
	Settings = 3,
	/** S13.2：暂停菜单 → 存档子面板（3 手动槽 + 1 自动槽）。 */
	Save = 4,
	/** S13.2：暂停菜单 → 读档子面板（同槽位列表，二次点击确认读取）。 */
	Load = 5,
};

/** S22：Minecraft 式「选项」页的分类（一个总页面，按分类切行）。S51 追加「界面」分类。 */
UENUM()
enum class EFactorySettingsCategory : uint8
{
	Video = 0,
	Audio = 1,
	Controls = 2,
	Language = 3,
	/** S51：UI 特效 / 减少动效（跟 FactoryUI::Fx 的全局档位绑定，不进 FFactorySettingsData）。 */
	UI = 4,
};

UCLASS()
class FACTORYGAME_API UFactoryMenuWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry,
	                                       const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseButtonUp(const FGeometry& InGeometry,
	                                     const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseMove(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override;
	virtual void NativeOnMouseLeave(const FPointerEvent& InMouseEvent) override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	// ---- 打开/关闭 ----
	void OpenMainMenu();
	void OpenPauseMenu();
	void OpenSettings(EFactoryMenuScreen ReturnScreen);
	/** S10.4 设置页 Esc「返回上一级」；S22 起 = Minecraft 的 Done：保存后返回。 */
	void BackFromSettings();
	/** S22：「完成」/ Esc —— 写 GameUserSettings.ini 并返回进入设置前的页面。 */
	void ConfirmSettingsAndBack();
	/** S22：只把当前分类重置为 factory defaults（预览，不保存）。 */
	void RestoreCurrentCategoryDefaults();
	/** S22：丢弃未保存预览，回到打开设置时的已保存 baseline（验收/内部用，无 UI 按钮）。 */
	void DiscardSettingsChanges();
	/** S13.2：暂停菜单 → 存档子面板。 */
	void OpenSaveMenu();
	/** S13.2：暂停菜单 → 读档子面板。 */
	void OpenLoadMenu();
	/** S13.2：存档/读档子面板 Esc「返回上一级」（回暂停菜单，清掉待确认状态）。 */
	void BackToPauseMenu();
	void CloseMenus();
	bool IsOpen() const { return CurrentScreen != EFactoryMenuScreen::None; }
	EFactoryMenuScreen GetScreen() const { return CurrentScreen; }
	FString GetScreenName() const;
	/** S51 验收：设置页已打开时切到指定分类（0 视频 / 1 音频 / 2 控制 / 3 语言 / 4 界面）。 */
	void SelectSettingsCategory(int32 CategoryIndex);

	/** S13.2：当前是否在存档/读档子面板（Esc 需要先回暂停菜单）。 */
	bool IsSlotSubScreen() const
	{
		return CurrentScreen == EFactoryMenuScreen::Save || CurrentScreen == EFactoryMenuScreen::Load;
	}

	/** S13.2：子面板底部状态行（保存中/完成/不可用等，日志与截图证据）。 */
	const FString& GetStatusLine() const { return StatusLine; }

	/** S13.2：每个槽位的当前显示行（日志/验收命令用）。 */
	TArray<FString> GetSlotLines() const;

	/** S13.2：待确认的槽位按钮 id（空 = 无）。 */
	const FString& GetPendingSlotButtonId() const { return PendingSlotButtonId; }

	/** 菜单当前是否把游戏暂停了（关闭时恢复）。 */
	bool IsGamePausedByMenu() const { return bPausedGame; }

	// ---- 点击（鼠标与验收命令共用）----
	bool HandleClickAtScreenPosition(const FVector2D& ScreenPosition);
	/** 按按钮 id 点击（走同一个 Handler）。 */
	bool ClickButton(const FString& ButtonId);
	FVector2D GetButtonScreenCenter(const FString& ButtonId) const;
	FString GetButtonLabel(const FString& ButtonId) const;

	// ---- S44 开始界面（标题页）----
	/** 用指定种子开始新世界（<=0 则随机）：状态机 NewGame 路径。 */
	void StartNewWorldWithSeed(int32 Seed);
	/** 标题页机位：抬高、绕出生点缓慢环视的世界镜头（离开标题页即还原第一人称）。 */
	void ApplyStartCamera();
	void RestoreStartCamera();

	// ---- 状态 ----
	const FString& GetLastActionText() const { return LastActionText; }
	const FString& GetLastNavLine() const { return LastNavLine; }
	FString GetSettingsSummary() const;

	/** 设置页数值变化后刷新高亮/文本。 */
	void RefreshSettings();

	// ---- S22 Minecraft 式选项页 ----

	/** 当前分类（视频/音频/控制/语言），切换只改显示，不保存。 */
	void ShowSettingsCategory(EFactorySettingsCategory Category);
	EFactorySettingsCategory GetSettingsCategory() const { return CurrentCategory; }
	FString GetSettingsCategoryName() const;
	/** 是否有「未保存」的预览改动（完成/Esc 才保存）。 */
	bool IsSettingsDirty() const { return bSettingsDirty; }
	const FString& GetSettingsStatusLine() const { return SettingsStatusLine; }
	/** 打开设置时记下的已保存值 / factory defaults / 当前编辑值（日志与验收）。 */
	FString GetSettingsBaselineSummary() const;
	FString GetSettingsDefaultsSummary() const;
	FString GetSettingsEditSummary() const;
	/** 只读键位列表的文本（验收日志用）。 */
	FString GetKeyListSummary() const;

	// ---- S19 设置页滑条（视角速度 / 视角平滑）----

	/** 滑条 id（视频亮度 / 音频四条 / 控制两条）。 */
	static const TCHAR* LookSpeedSliderId;
	static const TCHAR* LookSmoothingSliderId;
	static const TCHAR* BrightnessSliderId;
	/** S30：曝光补偿滑条（0–100 → 7–13 EV，50 = 10.0 EV）。 */
	static const TCHAR* ExposureSliderId;
	static const TCHAR* MasterVolumeSliderId;
	static const TCHAR* AmbientVolumeSliderId;
	static const TCHAR* MachineVolumeSliderId;
	static const TCHAR* UIVolumeSliderId;

	/** 按滑条 id 设值（走与拖动完全相同的路径：立刻生效 + 持久化）。返回是否命中。 */
	bool SetSliderValue(const FString& SliderId, float Value);

	/** 当前滑条对应的设置值（speed 为倍率，smoothing 为 0–10）。 */
	float GetSliderValue(const FString& SliderId) const;

	/** 滑条右侧数值文案（截图/日志用）。 */
	FString GetSliderValueLabel(const FString& SliderId) const;

	/** 滑条轨道上 Ratio(0–1) 处的屏幕坐标（验收命令用来模拟真实点击/拖动）。 */
	FVector2D GetSliderScreenPoint(const FString& SliderId, float Ratio) const;

	/** 正在拖动的滑条下标（-1 = 无）。 */
	int32 GetDraggingSlider() const { return DraggingSlider; }

	/** 屏幕点命中哪个滑条（命中则会开始拖动并立刻设值）。 */
	bool HandleSliderPress(const FVector2D& ScreenPosition);
	/** 拖动中：按屏幕 X 更新当前滑条。 */
	void HandleSliderDrag(const FVector2D& ScreenPosition);
	void EndSliderDrag();

	/** S18：软件指针位置（截图用；实际鼠标移动也会更新）。 */
	void SetCursorMarkerPosition(const FVector2D& ScreenPosition);

protected:
	void BuildLayout();
	void BuildMainScreen();
	/** S45：标题页 ASCII 地球：按自转角重绘字符画（只在标题页，限帧）。 */
	void TickGlobe(float DeltaSeconds);
	void BuildPauseScreen();
	void BuildSettingsScreen();
	/** S22：四个分类的行式列表（label + 控件），各自一个全屏 Canvas。 */
	void BuildVideoRows();
	void BuildAudioRows();
	void BuildControlsRows();
	void BuildLanguageRows();
	/** S51：第五分类「界面」的两行 —— UI 特效档位 / 减少动效。 */
	void BuildUIRows();
	/** S22：分类 Canvas 的显示/隐藏 + 标签高亮。 */
	void ApplySettingsCategoryVisibility();
	/** S22：循环/开关按钮的当前值文案。 */
	void RefreshSettingsControlLabels();
	/** S22：状态行（未保存 / 已保存）与摘要行。 */
	void RefreshSettingsStatus();
	/** S22：把 Edit 预览到运行时并标记未保存。 */
	void PreviewSettingsEdit(const FString& Reason);
	/** S22：当前分类的 factory defaults 值（恢复默认用）。 */
	void ApplyCategoryDefaults(EFactorySettingsCategory Category);
	UCanvasPanel* GetSettingsRowCanvas() const;
	/** S13.2：存档面板（4 槽位 + 状态行 + 返回）。 */
	void BuildSaveScreen();
	/** S13.2：读档面板（同槽位布局，文案不同）。 */
	void BuildLoadScreen();
	/** S13.2：存档/读档面板共用布局；bLoadScreen 决定 id 前缀与文案。 */
	void BuildSlotScreen(EFactoryMenuScreen Screen, bool bLoadScreen);
	void AddButton(EFactoryMenuScreen Screen, const TCHAR* Id, const FString& Label, const FVector2D& Position,
	               const FVector2D& Size, int32 FontSize = 22);
	UTextBlock* AddText(EFactoryMenuScreen Screen, const FString& Text, const FVector2D& Position,
	                    const FVector2D& Size, int32 FontSize, const FLinearColor& Color,
	                    ETextJustify::Type Justify = ETextJustify::Center);
	void ShowScreen(EFactoryMenuScreen Screen);
	// ---- S51 UI 特效接入 ----
	/**
	 * 菜单内部的换页入口：bWipe 时先播 0.5s 转场 wipe，0.22s 后在 NativeTick 里才真正 ShowScreen
	 * （菜单打开时游戏是暂停的，World Timer 不可靠，所以用 NativeTick 倒计时）。
	 * 离开菜单的动作（新游戏/退出/继续游戏）不走这里，直接走各自的流程。
	 */
	void RequestScreen(EFactoryMenuScreen Screen, bool bWipe = true);
	/** S51：主菜单刚出现时的一次性演出 —— 开机扫描 + 标题故障 + 副标题打字机 + 开机自检块。 */
	void StartMainMenuEffects();
	/** S51：主菜单左上「BOOT // 开机自检」块的静态内容行（每行一个打字机）。 */
	void BuildBootSelfCheck();
	/** S51：开机自检块的逐行打字机错峰推进（NativeTick 驱动）。 */
	void TickBootSelfCheck(float DeltaSeconds);
	void ExecuteAction(const FString& ButtonId);
	void SetMenuPause(bool bPause);
	void UpdateButtonColors();

	// ---- S13.2 存读档槽位 ----
	/** 按当前扫描结果刷新 4 行槽位文案（含待确认/不可用状态）。 */
	void RefreshSlotRows();
	/** 底部状态行 + 可选 HUD toast。 */
	void SetStatusLine(const FString& Text);
	/** 修改按钮文案（槽位行是动态的）。 */
	void SetButtonLabel(const FString& ButtonId, const FString& Label);
	/** 点击槽位：存档 = 空槽直接写 / 已有槽二次确认；读档 = 二次确认后加载。 */
	void HandleSlotClick(bool bLoadScreen, int32 SlotIndex);
	/** 延迟一帧再落盘，让「保存中…」toast 真实显示一帧（暂停时 FTSTicker 仍走）。 */
	void BeginSaveToSlot(const FString& SlotId);
	void FinishSaveToSlot(const FString& SlotId);
	/** 读档：调用 S4 reader（世界重置/HUD 恢复由 USimSubsystem 完成），成功后关菜单恢复游戏。 */
	void LoadFromSlot(const FString& SlotId);
	/** 通过菜单开始新会话后写自动槽（Auto.aur1）。 */
	void AutoSaveCurrentSession(const TCHAR* Reason);
	/** 清掉「再点一次确认」状态。 */
	void ClearSlotConfirmation();
	/** 取第 Index 个槽位按钮 id（save.slot.N / load.slot.N）。 */
	FString SlotButtonId(bool bLoadScreen, int32 SlotIndex) const;
	/** 通过 HUD 弹 toast（菜单不直接持有 HUD）。 */
	void ShowHudToast(const FString& Text, float Seconds = 4.0f) const;

	bool FindButtonAt(const FVector2D& ScreenPosition, int32& OutIndex) const;
	int32 FindButtonIndex(const FString& ButtonId) const;
	class AFactoryPlayerController* GetFactoryPC() const;

	/** S19：设置页滑条（视角速度 / 视角平滑）。轨道 + 填充 + 把手 + 数值。 */
	struct FMenuSliderMeta
	{
		FString Id;
		float Min = 0.0f;
		float Max = 1.0f;
		float Step = 0.1f;
		FVector2D TrackPosition = FVector2D::ZeroVector;
		FVector2D TrackSize = FVector2D::ZeroVector;
		EFactoryMenuScreen Screen = EFactoryMenuScreen::Settings;
		/** S22：设置页分类（-1 = 不属于分类/标签/底部按钮）。 */
		int32 Category = INDEX_NONE;
		TObjectPtr<UBorder> Track;
		TObjectPtr<UBorder> Fill;
		TObjectPtr<UBorder> Handle;
		TObjectPtr<UCanvasPanelSlot> FillSlot;
		TObjectPtr<UCanvasPanelSlot> HandleSlot;
		TObjectPtr<UTextBlock> ValueText;
	};

	/** S19：画一条滑条（轨道/填充/把手/数值）并登记到 Sliders。 */
	void AddSlider(EFactoryMenuScreen Screen, const TCHAR* Id, float Min, float Max, float Step,
	               const FVector2D& TrackPosition, const FVector2D& TrackSize,
	               const FVector2D& ValuePosition, const FVector2D& ValueSize);
	/** S19：按当前设置刷新所有滑条的填充宽度/把手位置/数值文案。 */
	void RefreshSliders();
	/** 设置页内按屏幕 X 把值写进滑条（会按 Step 量化）。 */
	void ApplySliderFromScreenX(int32 SliderIndex, float ScreenX);
	int32 FindSliderIndex(const FString& SliderId) const;

	TArray<FMenuSliderMeta> Sliders;

	int32 DraggingSlider = -1;

	struct FMenuButtonMeta
	{
		FString Id;
		FString Label;
		FVector2D Position = FVector2D::ZeroVector;
		FVector2D Size = FVector2D::ZeroVector;
		EFactoryMenuScreen Screen = EFactoryMenuScreen::None;
		/** S22：设置页分类（-1 = 标签/完成/恢复默认/其它页）。 */
		int32 Category = INDEX_NONE;
		bool bChoice = false;
		/** S27：1 px 细边框层（选中/悬停时改成青色）。 */
		TObjectPtr<UBorder> Edge;
		TObjectPtr<UBorder> Border;
		TObjectPtr<UTextBlock> Text;
		/** S51c：主菜单/暂停页的「编号 + 英文」行装饰（其它页为空）。 */
		TObjectPtr<UTextBlock> IndexText;
		TObjectPtr<UTextBlock> EnglishText;
		int32 FontSize = 16;
	};

	UPROPERTY(Transient)
	TObjectPtr<UBorder> RootBorder;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> RootCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> MainCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> PauseCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> SettingsCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> SaveCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> LoadCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SettingsSummaryText;

	/** S22：状态行（「未保存」/「已保存」）。 */
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SettingsStatusText;

	/** S22：四个分类的行 Canvas（挂在 SettingsCanvas 下，按分类显示）。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UCanvasPanel>> SettingsCategoryCanvases;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> VolumeValueText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SaveStatusText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> LoadStatusText;

	/** S18：菜单打开时跟随鼠标的软件指针（硬件光标不进截图）。 */
	UPROPERTY(Transient)
	TObjectPtr<UBorder> CursorMarker;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanelSlot> CursorMarkerSlot;


	// ---- S44 开始界面 ----
	/** 标题页是否把 HUD 收起来了（关菜单时恢复原可见性）。 */
	bool bHudHiddenByMenu = false;
	/** 标题页机位（ACameraActor，离开标题页时销毁）。 */
	UPROPERTY(Transient)
	TObjectPtr<AActor> StartCamera;
	FVector StartCameraCenter = FVector::ZeroVector;
	float StartCameraAngleDeg = 0.0f;
	FTSTicker::FDelegateHandle StartCameraTicker;
	ESlateVisibility SavedHudVisibility = ESlateVisibility::SelfHitTestInvisible;

	// ---- S45 标题页 ASCII 地球 ----
	/** 标题页右侧的字符画地球文本块（引擎 Mono 字体；离开标题页时随 MainCanvas 一起折叠）。 */
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> GlobeText;
	/** 自转角（弧度）与限帧计时。 */
	float GlobeAngleRad = 0.0f;
	float GlobeFrameClock = 0.0f;
	TArray<FMenuButtonMeta> Buttons;

	// ---- S51 UI 特效（全部由 NativeTick 驱动，不建 Timer：菜单打开时游戏暂停，World Timer 不可靠）----
	/** 全屏特效层：挂在 RootCanvas 上，ZOrder 9000（0.62 遮罩与所有页面之上）。 */
	UPROPERTY(Transient)
	TObjectPtr<UFactoryUIEffectLayer> FxLayer;
	/** 主菜单巨字标题「world」—— 故障效果的宿主，不能每帧重设它的文本。 */
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TitleText;
	FFactoryUIGlitchText TitleGlitch;
	/** 主菜单副标题的全文（打字机每次切到主菜单都从头打）。 */
	FString SubtitleFullText;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SubtitleText;
	FFactoryUITypewriter SubtitleWriter;
	/** 悬停轻故障：复用同一个实例，换按钮时先 Reset 再 Bind，避免上一段故障残留。 */
	FFactoryUIGlitchText HoverGlitch;
	/** 开机自检块：每行一个文本块 + 一个打字机（逐行错峰出现）。 */
	TArray<TObjectPtr<UTextBlock>> BootLineTexts;
	TArray<FFactoryUITypewriter> BootLineWriters;
	TArray<FString> BootLineStrings;
	TArray<float> BootLineDelays;
	bool bBootTyping = false;
	/** 待切换的目标页面（None = 没有待切换）与剩余延迟。 */
	EFactoryMenuScreen PendingScreen = EFactoryMenuScreen::None;
	float PendingScreenDelay = 0.0f;

	EFactoryMenuScreen CurrentScreen = EFactoryMenuScreen::None;
	EFactoryMenuScreen SettingsReturnScreen = EFactoryMenuScreen::Main;

	// ---- S22 Minecraft 式设置页状态 ----
	/** 当前分类；打开设置默认视频（与截图/人工入口一致）。 */
	EFactorySettingsCategory CurrentCategory = EFactorySettingsCategory::Video;
	/** 正在往哪个分类 Canvas 里加行（-1 = SettingsCanvas 本身）。 */
	int32 BuildCategory = INDEX_NONE;
	bool bBuildingSettingsRows = false;
	/** 有未保存的预览改动。 */
	bool bSettingsDirty = false;
	/** 打开设置时从磁盘读回的已保存值（reopen / 丢弃预览的基准）。 */
	FFactorySettingsData SettingsBaseline;
	/** factory defaults（「恢复默认」的基准）。 */
	FFactorySettingsData SettingsDefaults;
	/** 当前编辑值；控件改动先写这里，再 Preview 到运行时。 */
	FFactorySettingsData SettingsEdit;
	FString SettingsStatusLine;

	FString LastActionText;
	FString LastNavLine;
	/** S13.2：子面板底部状态行（也与 HUD toast 同步）。 */
	FString StatusLine;
	/** S13.2：待「再点一次确认」的槽位按钮 id；空 = 无。 */
	FString PendingSlotButtonId;
	/** S13.2：正在落盘的槽名（异步一帧，用于防重入）。 */
	FString PendingSaveSlotId;
	int32 HoveredIndex = -1;
	bool bLayoutBuilt = false;
	bool bPausedGame = false;
	bool bSaveInProgress = false;
};
