// world - S10.2 HUD（S27 科幻实用主义重排）。
//
// S27 起 HUD 只保留「必要信息」，键位全部移到 H 帮助浮层与设置 → 控制页：
//   - 左上：一条状态带 —— 电力 / 生命 / 威胁（一行）+ 一行极淡的 Tick/机器诊断 +
//          仅在有电网警告/护盾破裂时出现的提醒行；首次进入的场景摘要也收在这里（一行，6 秒）。
//   - 右上：目标一行小字（U 收起/展开），下一行是极淡的引导进度（不带键位）。
//   - 顶部中央：toast（单行）。
//   - 左下：建造提示（仅建造模式/拆除模式显示）。
//   - 右下：建造栏（仅建造模式显示）。
//   - 底部中：10 格快捷栏 + 选中格（始终显示，面板打开时隐藏）。
//   - 中央：1 px 准心 + 一行短交互提示（无卡片底）。
//
// 视觉：所有块统一用 UFactorySciFiFrame（深色半透明 + 1 px 细线 + 角落标记 + 青色强调），
// 字号走 FactoryUI::FontMicro/Small/Body；数字用定宽字段右对齐，不逐块手写边框。
//
// 自测兼容：S7/S8 的英文内部行 getter（GetBuildLine/GetGhostLine/GetTechLine/GetCombatLine/
// GetShieldLine/GetWarningLine/GetToastLine）与 S18/S21 的交互行 getter 保留，显示层可换皮。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
// S51：UI 特效内核（FFactoryUITypewriter / FFactoryUIGlitchText 是值成员，需要完整定义）。
#include "FactoryUIEffects.h"

#include "FactoryHUDWidget.generated.h"

class UBorder;
class UCanvasPanel;
class UFactoryInventoryWidget;
class UFactoryMachinePanelWidget;
class UFactorySciFiFrame;
class UFactoryTechTreeWidget;
class UFactoryUIEffectLayer;
class UHorizontalBox;
class UImage;
class USizeBox;
class UTextBlock;
class UVerticalBox;

UCLASS()
class FACTORYGAME_API UFactoryHUDWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	/** 立刻按当前运行时状态刷新一次（测试/截图用）。 */
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void RefreshFromSimulation();

	// ---- 背包（Tab）----
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool ToggleInventory();
	/** S30：显式开/关（状态机切换用，避免「切换」语义导致的二次翻转）。 */
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool SetInventoryOpen(bool bOpen);
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsInventoryOpen() const;
	UFactoryInventoryWidget* GetInventoryPanel() const { return InventoryPanel; }

	// ---- 科技树（N）----
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool ToggleTechTree();
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void OpenTechTree();
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void CloseTechTree();
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsTechTreeOpen() const;
	UFactoryTechTreeWidget* GetTechTree() const { return TechTreePanel; }

	// ---- 机器面板（G / 点击机器）----
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool OpenMachinePanelForTile(int32 X, int32 Y);
	bool OpenMachinePanelForMachine(std::uint32_t EntityId);
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void CloseMachinePanel();
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsMachinePanelOpen() const;
	UFactoryMachinePanelWidget* GetMachinePanel() const { return MachinePanel; }

	/** 背包/科技树/机器面板/H 帮助任一打开（输入模式与幽灵刷新用）。 */
	bool IsAnyOverlayOpen() const;

	// ---- S27 目标折叠（U）----
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void ToggleGoalFold();
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsGoalFolded() const { return bGoalFolded; }

	// ---- S18 准心 / 交互提示 ----

	/** 准心目标：名称 + 键位提示；颜色随目标类型变化。S27 只显示一行短文本（无卡片底）。 */
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void SetInteractionTarget(const FString& Name, const FString& Hint, const FLinearColor& Color);

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void ClearInteractionTarget();

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void SetCrosshairVisible(bool bVisible);

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsCrosshairVisible() const { return bCrosshairVisible; }

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	const FString& GetInteractionLine() const { return LastInteractionLine; }

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	FLinearColor GetCrosshairColor() const { return CrosshairColor; }

	// ---- 提示 ----
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void ShowToast(const FString& Text, float Seconds = 4.0f);
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void ShowWelcome(const FString& Text, float Seconds = 6.0f);
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsWelcomeVisible() const { return WelcomeRemainingSeconds > 0.0f; }

	/** 截图/验收：立刻收起首次进入摘要（不等 6 秒）。 */
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void DismissWelcome();

	const FString& GetWelcomeLine() const { return LastWelcomeLine; }

	/** 无头验收：HUD 上确实创建了 50 个格子（S25：快捷栏 10 + 背包 40）。 */
	int32 GetInventorySlotCount() const;

	// ---- 只读文本（S7/S8 自测兼容：保持英文内部行）----
	const FString& GetBuildLine() const { return LastBuildLine; }
	const FString& GetGhostLine() const { return LastGhostLine; }
	const FString& GetWarningLine() const { return LastWarningLine; }
	const FString& GetTechLine() const { return LastTechLine; }
	const FString& GetCombatLine() const { return LastCombatLine; }
	const FString& GetShieldLine() const { return LastShieldLine; }
	const FString& GetToastLine() const { return LastToastLine; }

	// ---- S10.2 / S27 查询（无头验收/截图/控制台）----
	const FString& GetNextUnlockLine() const { return LastNextUnlockLine; }
	const FString& GetGuideLine() const { return LastGuideLine; }
	const FString& GetHotbarLine() const { return LastHotbarLine; }
	const FString& GetPowerDisplayLine() const { return LastPowerDisplayLine; }
	/** S27：内部状态行（电力 / 威胁；生命显示已隐藏，selfcheck 读这条）。 */
	const FString& GetStatusLine() const { return LastStatusLine; }
	/** S27：HUD 上的键位长文已被删除；该 getter 永远返回空串（selfcheck 反向校验）。 */
	const FString& GetControlsLine() const { return LastControlsLine; }
	bool HasLegacyKeyText() const { return !LastControlsLine.IsEmpty(); }
	/** S27：建造提示（左下）当前是否可见（只有建造/拆除模式才显示）。 */
	bool IsBuildHintVisible() const;
	/** S27：建造栏（右下）当前是否可见（同样只在建造/拆除模式显示）。 */
	bool IsBuildPaletteVisible() const;
	/** S27：准心各段的最小边长（应为 1 px；验收/回归用）。 */
	float GetCrosshairMinExtent() const;
	/** S11 建造栏摘要（控制台/自测/截图日志）：条目数、锁定数、当前选中。 */
	const FString& GetBuildPaletteLine() const { return LastBuildPaletteLine; }
	int32 GetBuildPaletteCount() const { return BuildChipTexts.Num(); }
	int32 GetBuildPaletteLockedCount() const;
	int32 GetGuideStep() const { return GuideStep; }
	bool IsHotbarVisible() const;
	int32 GetHotbarSlotCount() const { return HotbarBorders.Num(); }

protected:
	void BuildLayout();
	void BuildGoalFrame();
	void BuildToastFrame();
	void BuildHotbar();
	void BuildCrosshair();
	void BuildInteractionHint();
	void BuildBuildFrame();
	void BuildBuildPaletteFrame();
	void CreateSubPanels();
	/** S51：创建全屏特效层（RootCanvas 最后一个子项、ZOrder 9000、不挡输入）。 */
	void EnsureFxLayer();
	void BuildBuildPalette(class UVerticalBox* ParentBox, class UBorder* ParentInner);
	void RefreshBuildLines();
	void RefreshBuildPalette();
	void RefreshHotbar();
	void UpdateGuide();
	void BuildWelcomeText(class USimSubsystem* Sim, FString& OutText) const;

	static UTextBlock* AddLine(class UVerticalBox* Box, UTextBlock* Text, float Top, float Bottom);

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> RootCanvas;

	// ---- S51 UI 特效（全屏层 + toast 打字机 + 状态带故障；全部由 NativeTick 驱动）----
	/** 全屏特效层（按需求已停用绘制，仍挂着以兼容调用）；不挡输入。 */
	UPROPERTY(Transient)
	TObjectPtr<UFactoryUIEffectLayer> FxLayer;

	/** toast 逐字揭示（ShowToast 起，NativeTick 推进；Off 档 Start 直接全文）。 */
	FFactoryUITypewriter ToastTypewriter;

	/** 警报只在「刚进入异常」那一帧触发；首帧只记基线（读档/切场景回来不补弹）。 */
	bool bFxAlertStateInit = false;
	bool bFxPowerCriticalPrev = false;
	bool bFxHealthCriticalPrev = false;
	bool bFxThreatCriticalPrev = false;
	/** 开机扫描只放一次（NativeConstruct 可能被重复调用）。 */
	bool bFxBootPlayed = false;

	// 左上状态带已按需求删除（电力挪到快捷栏右侧，生命显示隐藏）。
	// 快捷栏右侧：能源格（百分比；供电不足 100% 时变红）。
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> PowerChipText;

	// 右上：目标一行（U 折叠）+ 引导小字
	UPROPERTY(Transient)
	TObjectPtr<UFactorySciFiFrame> GoalFrame;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> NextTechText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> GuideText;

	// 顶部中央 toast
	UPROPERTY(Transient)
	TObjectPtr<UFactorySciFiFrame> ToastFrame;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> ToastText;

	// 左下：建造提示（仅建造模式）
	UPROPERTY(Transient)
	TObjectPtr<UFactorySciFiFrame> BuildFrame;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> BuildText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> GhostText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> MachineHintText;

	// 右下：建造栏（仅建造模式）
	UPROPERTY(Transient)
	TObjectPtr<UFactorySciFiFrame> BuildPaletteFrame;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> BuildPaletteTitle;

	/** 清单 8/9/10：当前分类/机械子类/尺寸筛选提示行（滚轮切换）。 */
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> BuildFilterText;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UBorder>> BuildChipBorders;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> BuildChipTexts;

	// 底部中：10 格快捷栏（图案格：图标居中 / 数量右下 / 序号左上）
	UPROPERTY(Transient)
	TObjectPtr<UHorizontalBox> HotbarRow;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UBorder>> HotbarBorders;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UImage>> HotbarIcons;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> HotbarGlyphs;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> HotbarKeys;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> HotbarCounts;

	// 中央：1 px 准心 + 一行交互提示
	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> CrosshairCanvas;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UBorder>> CrosshairParts;

	UPROPERTY(Transient)
	TObjectPtr<USizeBox> InteractionBox;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> InteractionText;

	FString LastInteractionLine;
	FLinearColor CrosshairColor = FLinearColor::White;
	bool bCrosshairVisible = true;
	/** S27：准心各段的最小边长（构建时记录，验收读 1 px）。 */
	float CrosshairThickness = 0.0f;

	// 面板
	UPROPERTY(Transient)
	TObjectPtr<UFactoryInventoryWidget> InventoryPanel;

	UPROPERTY(Transient)
	TObjectPtr<UFactoryTechTreeWidget> TechTreePanel;

	UPROPERTY(Transient)
	TObjectPtr<UFactoryMachinePanelWidget> MachinePanel;

	// 自测兼容的英文内部行
	FString LastBuildLine;
	FString LastGhostLine;
	FString LastWarningLine;
	FString LastTechLine;
	FString LastCombatLine;
	FString LastShieldLine;
	FString LastToastLine;
	FString LastWelcomeLine;

	// S10.2 / S27 中文显示行 / 查询
	FString LastPowerDisplayLine;
	FString LastStatusLine;
	FString LastNextUnlockLine;
	FString LastGuideLine;
	FString LastHotbarLine;
	FString LastBuildPaletteLine;
	/** S27：HUD 不再显示键位；保持空串（selfcheck 反向校验）。 */
	FString LastControlsLine;

	float ToastRemainingSeconds = 0.0f;
	float WelcomeRemainingSeconds = 0.0f;
	bool bWelcomeHintConsumed = false;
	bool bLayoutBuilt = false;
	bool bGoalFolded = false;

	// 新手引导
	bool bGuideInitialized = false;
	bool bGuideBuildCameraDone = false;
	bool bGuideMachineDone = false;
	bool bGuideTechOpened = false;
	bool bGuideResearchDone = false;
	int32 GuideStep = 0;
};
