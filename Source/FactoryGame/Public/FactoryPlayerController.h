// world - S7 玩家控制器：V 俯视建造相机 + 鼠标网格建造/拆除 + 背包开关。
//
// 建造输入（game/11 §5）：
//   V        第一人称飞行 Pawn ↔ 俯视建造相机
//   1..0     选择快捷栏 1..10（格里有建筑物品时优先选中该建筑）
//   R        旋转 0..3（奇数旋转交换占地宽高）
//   X        拆除模式：按下左键点一格 / 拖动框选，松开批量拆除
//   左键     建造（拆除模式下是拆除）
//   E        50 格物品栏（Minecraft 语义；Tab / I 仍为备用键）
//   Q        丢弃选中物（生成可捡回的地面掉落物，右键拾取）
//   右键     交互（机器/矿脉/POI/掉落物/开舱/电梯；原来是 E）
//
// 鼠标 → 地块：从相机发射线，与「当前格地面高度」平面求交，迭代两次收敛。
// 地形是方块高度场，这个近似在 1 m 网格上足够；真正的碰撞体在换美术时再加。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"

#include "FactoryGameFlow.h"

#include "FactoryPlayerController.generated.h"

class AFactoryCharacter;
class AFactoryGhostPreview;
class AFactoryInteractionHighlight;
class UFactoryHelpWidget;
class UFactoryHUDWidget;
class UFactoryMenuWidget;
class UStaticMesh;

/** S18：准心 trace 命中的目标类型（只用于 HUD/高亮/交互，不进入 Sim）。 */
UENUM()
enum class EFactoryInteractKind : uint8
{
	None = 0,
	Machine = 1,
	Ore = 2,
	Poi = 3,
	Pipe = 4,
	Belt = 5,
	DroppedItem = 6, // Q 丢弃形成的地面掉落物（transient），右键拾取
};

/**
 * S30：五个互斥的 UI 状态。同一时刻只有一个状态，由控制器统一收口：
 *   Gameplay  第一/第三人称，GameOnly，无光标；
 *   BuildMode V 俯视建造相机，GameAndUI，光标可见；
 *   Inventory Tab 背包（S10.2 的科技树/机器面板也归到这个「HUD 面板」态），GameAndUI；
 *   Menu      主菜单/暂停/设置/存档，GameAndUI，游戏暂停；
 *   Help      H 键位浮层，GameAndUI；可从 Menu 打开（菜单先隐藏，关闭帮助后恢复）。
 *
 * 所有切换都走 AFactoryPlayerController::SyncUIState()，并打印
 * `UI: Gameplay->Inventory`。关闭面板一定回 Gameplay（Help 例外：回到打开前的 Menu）。
 */
UENUM()
enum class EFactoryUIState : uint8
{
	Gameplay = 0,
	BuildMode = 1,
	Inventory = 2,
	Menu = 3,
	Help = 4,
};

UCLASS()
class FACTORYGAME_API AFactoryPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AFactoryPlayerController();

	virtual void BeginPlay() override;
	virtual void SetupInputComponent() override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void PlayerTick(float DeltaTime) override;

	// ---- 相机 ----

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	void ToggleBuildCamera();

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	void EnterBuildCamera();

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	void LeaveBuildCamera();

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	bool IsBuildCameraActive() const { return bBuildCameraActive; }

	// ---- 建造 ----

	/** 选第 Index 个建造物（0 基）；当前快捷栏格里有可建造物品时优先选它。 */
	UFUNCTION(BlueprintCallable, Category = "World|Build")
	void SelectBuildIndex(int32 Index);

	UFUNCTION(BlueprintCallable, Category = "World|Build")
	void RotateBuild();

	UFUNCTION(BlueprintCallable, Category = "World|Build")
	void ToggleDemolishMode();

	UFUNCTION(BlueprintCallable, Category = "World|Build")
	bool IsDemolishMode() const { return bDemolishMode; }

	/** 鼠标射线 → 地块坐标（厘米/100，向下取整）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Build")
	bool GetMouseTile(int32& OutX, int32& OutY) const;

	/** 在 (X,Y) 刷新幽灵预览（PlayerTick 每帧调用；命令/自测也可直接调）。 */
	void UpdateGhostForTile(int32 X, int32 Y);

	// ---- 背包 ----

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool ToggleInventory();

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsInventoryOpen() const;

	// ---- S30 UI 状态机（Gameplay / BuildMode / Inventory / Menu / Help）----

	UFUNCTION(BlueprintCallable, Category = "World|UI")
	EFactoryUIState GetUIState() const { return UIState; }

	UFUNCTION(BlueprintCallable, Category = "World|UI")
	FString GetUIStateName() const;

	/** 一行完整快照：状态 / 输入模式 / 光标 / 可见面板数 / 各面板开关 / 迁移次数。 */
	UFUNCTION(BlueprintCallable, Category = "World|UI")
	FString GetUIStateSnapshot() const;

	/** 状态迁移次数（验收：V/Tab/Esc 20 轮应稳定增长，无面板叠加）。 */
	UFUNCTION(BlueprintCallable, Category = "World|UI")
	int32 GetUIStateTransitionCount() const { return UIStateTransitionCount; }

	UFUNCTION(BlueprintCallable, Category = "World|UI")
	FString GetLastUIStateTransition() const { return LastUIStateTransition; }

	/**
	 * 当前真正可见的「面板」数量（背包/科技树/机器面板/H 帮助/菜单）。
	 * 建造相机不是面板，不计入；正常应始终 <= 1。
	 */
	UFUNCTION(BlueprintCallable, Category = "World|UI")
	int32 CountVisibleUIPanels() const;

	// ---- S10.2 科技树（N）/ 机器面板（G / 点击机器）----

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool ToggleTechTree();

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsTechTreeOpen() const;

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool ToggleMachinePanel();

	/** 打开 (X,Y) 上的机器；没有机器返回 false。 */
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool OpenMachinePanelAt(int32 X, int32 Y);

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void CloseMachinePanel();

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsMachinePanelOpen() const;

	/** 当前 G 会打开哪台机器：建造相机下用鼠标格，否则用玩家 8 格内最近的机器。 */
	bool FindMachineTarget(int32& OutX, int32& OutY) const;

	/** 按当前面板/相机状态重设鼠标与输入模式（控制台验收命令也用它）。 */
	void SyncInputMode();

	// ---- S18 输入 / 准心 / 高亮 / 交互 ----

	/** C：第一人称 ↔ 第三人称（V 仍是俯视建造相机）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	void ToggleThirdPersonCamera();

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	bool IsThirdPersonCameraActive() const;

	/** 立刻按当前相机/鼠标位置刷新准心目标（命令/截图用；Tick 也会每帧调用）。 */
	void RefreshInteractionTarget();

	/** 左键/E 对当前准心目标交互（与鼠标左键走同一函数）。 */
	bool TryInteractWithTarget();

	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	void DebugInteract();

	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	bool HasInteractTarget() const { return bHasInteractTarget; }

	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	FString GetInteractTargetName() const { return InteractTargetName; }

	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	FString GetInteractionStatusLine() const;

	/** GameOnly / GameAndUI（HUD 日志与验收命令）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	FString GetInputModeName() const;

	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	bool IsCrosshairActive() const;

	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	bool IsInteractionHighlightVisible() const;

	UFUNCTION(BlueprintCallable, Category = "World|Interaction")
	bool IsInputCursorVisible() const { return bShowMouseCursor; }

	// ---- S19 视角灵敏度 / 平滑 ----

	/**
	 * 视角输入入口（Turn/LookUp 轴回调转到这里）。
	 * YawDegrees/PitchDegrees 是引擎 AxisConfig 缩放后的角度（0.07°/count 基准），
	 * 这里乘「视角速度」倍率；平滑等级 0 时立刻写 RotationInput（本帧生效、无额外延迟），
	 * 平滑 > 0 时先累计，由 PlayerTick 按 delta time 做指数平滑后写 RotationInput。
	 */
	void AddLookInput(float YawDegrees, float PitchDegrees);

	/** 设置改动后立刻套用（引擎轴灵敏度复位 0.07 + 速度倍率 + 平滑时间常数）。 */
	void ApplyLookSettings();

	/** 丢掉还没应用的旋转（打开菜单/面板、切相机时避免残留跳动）。 */
	void ResetPendingLook();

	/** 每帧打印 [S19][LOOK]：dt / fps / 输入 / 已应用 / 残余 / 控制旋转，便于验收。 */
	void SetLookDeltaLogEnabled(bool bEnabled);
	bool IsLookDeltaLogEnabled() const { return bLookDeltaLogEnabled; }

	float GetLookSpeed() const { return LookSpeedScale; }
	float GetLookSmoothing() const { return LookSmoothingLevel; }
	/** S22：反转 Y（设置页开关；只影响鼠标俯仰方向）。 */
	bool IsInvertYEnabled() const { return bInvertYEnabled; }
	/** 平滑时间常数（毫秒）：0 = 关，否则 = 等级 × 6 ms。 */
	float GetLookTimeConstantMs() const { return LookSmoothingTimeConstantMs; }
	/** 还没写进 RotationInput 的残余角度（度）与已应用帧数（验收用）。 */
	float GetPendingLookDegrees() const;
	int32 GetLookApplyFrames() const { return LookApplyFrames; }
	float GetLookAppliedYawTotal() const { return LookAppliedYawTotal; }

	// ---- S14 统一状态机入口（菜单/键位都走这里，不直接 OpenLevel） ----

	UFUNCTION(BlueprintCallable, Category = "World|Flow")
	void PauseGame();

	UFUNCTION(BlueprintCallable, Category = "World|Flow")
	void ResumeGame();

	UFUNCTION(BlueprintCallable, Category = "World|Flow")
	void StartGameSession(EFactorySessionKind Kind, int32 Seed = 0);

	/** 菜单读档：Loading → S4 reader → Playing；失败返回 false 并给出中文原因。 */
	bool LoadSaveSlotFromUI(const FString& SlotId, FString& OutMessage);

	UFUNCTION(BlueprintCallable, Category = "World|Flow")
	void ReturnToMainMenu();

	/** 退出：先写一次 Auto 再 QuitGame。 */
	UFUNCTION(BlueprintCallable, Category = "World|Flow")
	void QuitGameWithAutoSave();

	// ---- S27 H 键位帮助浮层（游戏 HUD 不再显示键位）----

	/** H：打开/关闭键位帮助；浮层在 viewport Z=20，可盖住暂停菜单。 */
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void ToggleHelp();

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void CloseHelp();

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	bool IsHelpOpen() const;

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	UFactoryHelpWidget* GetHelpWidget() const { return HelpWidget; }

	/** S21/S27 无头预检：没有 Slate 视口时也能建出帮助浮层（不 AddToViewport）。 */
	UFactoryHelpWidget* EnsureHelpForSelfCheck();

	/** U：收起/展开 HUD 右上的一行「目标」。 */
	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	void ToggleGoalFold();

	/** S14：交互距离上限（厘米）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Interaction")
	float InteractionRangeCm = 800.0f;

	/** 建造/拆除/机器交互 ≤8 m 检查；超出时 OutReason 给出中文原因。 */
	bool IsWithinInteractionRange(int32 TileX, int32 TileY, FString* OutReason = nullptr) const;

	/** S16：当前环境边界区（0=无，1=海洋，2=火山；只读，日志/验收用）。 */
	int32 GetEnvironmentZone() const { return EnvironmentZone; }

	// ---- S10.4 菜单（主菜单 / 暂停菜单 / 设置）----

	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	void OpenMainMenu();

	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	void OpenPauseMenu();

	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	void OpenSettingsMenu();

	/** S13.2：暂停菜单 → 存档子面板（3 手动槽 + 1 自动槽）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	void OpenSaveMenu();

	/** S13.2：暂停菜单 → 读档子面板（同槽位，二次点击确认读取）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	void OpenLoadMenu();

	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	void CloseMenu();

	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	bool IsMenuOpen() const;

	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	bool IsPauseMenuOpen() const;

	UFUNCTION(BlueprintCallable, Category = "World|Menu")
	UFactoryMenuWidget* GetMenuWidget() const { return MenuWidget; }

	/** Esc 的菜单分支（OnEscapePressed 与 world.menu esc 共用）。返回 true 表示已消费。 */
	bool HandleMenuEscape();

	/** 验收命令用：走与 Esc 键完全相同的 OnEscapePressed 分支。 */
	void SimulateEscape();

	/**
	 * S21：无头预检（-run=SelfCheck）用。没有 Slate 视口时 CreateHud 会跳过，
	 * 这里直接创建 UFactoryHUDWidget（不 AddToViewport），让 4 块/HUD 文本检查有
	 * 真实控件可读；正常游戏里 HudWidget 已存在，直接返回。只由 world.selfcheck 调。
	 */
	UFactoryHUDWidget* EnsureHudForSelfCheck();

	// ---- HUD 文本（只读） ----

	FString GetBuildStatusText() const;
	FString GetGhostStatusText() const;

	/** S10.2 中文显示行（HUD 用；英文 getter 留给 S7 自测）。 */
	FString GetBuildStatusTextCN() const;
	FString GetGhostStatusTextCN() const;
	FString GetMachineHintTextCN() const;

	UFUNCTION(BlueprintCallable, Category = "World|HUD")
	UFactoryHUDWidget* GetHudWidget() const { return HudWidget; }

	AFactoryGhostPreview* GetGhostPreview() const { return GhostPreview; }

	/** 截图/自测用：冻结鼠标驱动的幽灵刷新，让外部显式设置的幽灵位置保留下来。 */
	UPROPERTY(BlueprintReadWrite, Category = "World|Build")
	bool bFreezeGhostFromMouse = false;

	/** 建造相机离地高度（厘米）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Camera")
	float BuildCameraHeightCm = 4000.0f;

	/** 建造相机俯视角度（-90 = 正下方）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Camera")
	float BuildCameraPitch = -89.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|HUD")
	TSubclassOf<UFactoryHUDWidget> HudWidgetClass;

	/** 无头自测/控制台用：直接请求一次建造（不经过鼠标）。 */
	bool BuildAtTile(int32 X, int32 Y);
	bool DemolishAtTile(int32 X, int32 Y);
	bool DemolishRect(int32 X0, int32 Y0, int32 X1, int32 Y1);

	/** E：把当前选中快捷栏格的物品放进鼠标下的机器（发电机燃料/熔炉原料/箱子存货）。 */
	bool FeedMachineAt(int32 X, int32 Y);

	// ---- S8：研究 / 机器配方 / 快速存档 ----

	/** T：开始下一个可研究的 P1 科技（HUD 显示进度）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Research")
	void StartNextResearch();

	/** K / L：快速存档 / 读档（Saved/SaveGames/Quick.aur1）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Save")
	void QuickSave();

	UFUNCTION(BlueprintCallable, Category = "World|Save")
	void QuickLoad();

	/** F：鼠标下机器的配方循环（只列已解锁且适配该机器的配方）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Build")
	void CycleRecipeAtCursor();

	/** 无头自测/控制台：在指定地块循环配方。 */
	bool CycleRecipeAtTile(int32 X, int32 Y);

protected:
	AFactoryGhostPreview* EnsureGhostPreview();
	void CreateHud();
	void CreateMenuWidget();
	/** S27：创建 H 帮助浮层（AddToViewport(20)，高于暂停菜单 10）。 */
	void CreateHelpWidget();

	void OnLeftMousePressed();
	void OnLeftMouseReleased();
	void OnEscapePressed();
	void OnToggleInventoryKey();
	void OnHelpKey();
	void OnGoalFoldKey();
	void OnInteractPressed();
	void OnDropItemKey(); // Minecraft Q：丢弃选中物（生成可捡回的地面掉落物）
	void OnCycleRecipeKey();
	void OnToggleTechTreeKey();
	void OnMachinePanelKey();
	void ApplySurvivalSlow();

	void SelectBuild0();
	void SelectBuild1();
	void SelectBuild2();
	void SelectBuild3();
	void SelectBuild4();
	void SelectBuild5();
	void SelectBuild6();
	void SelectBuild7();
	void SelectBuild8();
	void SelectBuild9();
	void CycleBuildPrev();
	void CycleBuildNext();
	/** 清单 8/9/10：鼠标滚轮切换建造栏分类 / 机械子类 / 尺寸筛选。 */
	void CycleBuildFilterNext();
	void CycleBuildFilterPrev();

	void FollowPawnWithCamera();

	// ---- S18 ----
	void UpdateInteraction();
	void ClearInteractionTarget();
	void EnsureHighlightActor();
	void UpdateHighlightForTarget();
	void FocusOreOnTile(int32 TileX, int32 TileY);
	void UpdateInputModeIfNeeded();
	void LogInputSetup();
	FString ComputeInputModeName() const;

	// ---- S30 UI 状态机内部 ----

	/** 由实际 widget/相机标志推导当前状态；任何不一致都会被自动收口。 */
	EFactoryUIState ComputeActualUIState() const;
	/** 重新计算并（必要时）打印 `UI: A->B`；不做输入模式设置，避免递归。 */
	void SyncUIState(const TCHAR* Reason);
	void SetUIState(EFactoryUIState NewState, const TCHAR* Reason);
	static FString UIStateToString(EFactoryUIState State);

	/** 关闭背包/科技树/机器面板（不主动 Sync，调用方批量切换后只打一次迁移）。 */
	bool CloseHudPanels();
	/** 只做建造相机的进出，不 Sync；公开入口负责一次状态迁移。 */
	bool EnterBuildCameraInternal();
	void LeaveBuildCameraInternal();
	/** 打开菜单前清场：关闭帮助/面板、退出建造相机、恢复被帮助隐藏的菜单。 */
	void PrepareMenuTransition();
	/** 面板切换被拒绝时的 HUD 提示（无 HUD 时只写日志）。 */
	void ShowUIHint(const FString& Text);

	// ---- S19 ----
	/** 把残余旋转按 delta time 平滑地写进 RotationInput（每帧一次，PlayerTick 最前面）。 */
	void ApplySmoothedLook();
	void LogLookDelta();

	/** 视角速度倍率（0.2–3.0）与平滑等级（0–10）。 */
	float LookSpeedScale = 1.0f;
	float LookSmoothingLevel = 4.0f;
	float LookSmoothingTimeConstantMs = 24.0f;
	/** S22：反转 Y（设置页开关）。 */
	bool bInvertYEnabled = false;
	/** 还没写进 RotationInput 的旋转（度）。 */
	float PendingLookYaw = 0.0f;
	float PendingLookPitch = 0.0f;
	/** 本帧 delta time（轴回调与平滑共用，PlayerTick 开头更新）。 */
	float LookFrameDeltaSeconds = 0.016f;
	bool bLookDeltaLogEnabled = false;
	int32 LookApplyFrames = 0;
	float LookAppliedYawTotal = 0.0f;
	/** 本帧实际写进 RotationInput 的角度（日志用）。 */
	float FrameAppliedLookYaw = 0.0f;
	float FrameAppliedLookPitch = 0.0f;
	FRotator LastLoggedControlRotation = FRotator::ZeroRotator;
	double LookLogStartSeconds = 0.0;

	UPROPERTY(Transient)
	TObjectPtr<UFactoryHUDWidget> HudWidget;

	UPROPERTY(Transient)
	TObjectPtr<UFactoryMenuWidget> MenuWidget;

	/** S27：H 键位帮助浮层（viewport Z=20，可盖住暂停菜单）。 */
	UPROPERTY(Transient)
	TObjectPtr<UFactoryHelpWidget> HelpWidget;

	UPROPERTY(Transient)
	TObjectPtr<AFactoryGhostPreview> GhostPreview;

	/** S18：准心目标的金色平面描边（后处理）。 */
	UPROPERTY(Transient)
	TObjectPtr<AFactoryInteractionHighlight> InteractionHighlight;

	// S18：准心目标状态（每帧重建，只读 Sim）
	EFactoryInteractKind InteractKind = EFactoryInteractKind::None;
	int32 InteractTileX = 0;
	int32 InteractTileY = 0;
	std::uint32_t InteractDroppedItemId = 0xFFFFFFFFu; // 右键拾取目标（World::Sim::EntityId）
	FString InteractTargetName;
	FString InteractHint;
	FVector InteractLocation = FVector::ZeroVector;
	FVector InteractExtent = FVector::ZeroVector;
	float InteractDistanceCm = 0.0f;
	bool bHasInteractTarget = false;
	bool bInteractInRange = false;
	FString LastInteractKey;

	/** S18：输入模式只在变化时 SetInputMode + 打日志。 */
	FString LastInputModeLine;
	int32 LastInputState = -1;

	bool bBuildCameraActive = false;
	bool bDemolishMode = false;
	bool bInventoryOpen = false;
	bool bLeftMouseDown = false;
	int32 DemolishStartX = 0;
	int32 DemolishStartY = 0;
	int32 LastGhostX = 0;
	int32 LastGhostY = 0;
	bool bHasGhostTile = false;
	float CachedBaseMoveSpeed = -1.0f;

	// S30：五态 UI 状态机（同一时刻只有一个）。
	EFactoryUIState UIState = EFactoryUIState::Gameplay;
	/** H 帮助打开前的状态：Menu 时关闭帮助回到菜单，其余回 Gameplay。 */
	EFactoryUIState UIStateBeforeHelp = EFactoryUIState::Gameplay;
	/** 帮助从菜单打开时临时隐藏菜单，关闭帮助后恢复（保证同一时刻只有一个面板可见）。 */
	bool bMenuSuspendedForHelp = false;
	int32 UIStateTransitionCount = 0;
	FString LastUIStateTransition;

	// S16/S45 环境边界（火山/海洋）。0 = 无，1 = 海洋（深海），2 = 火山（高温）。
	// S45 起不再压移速，改为持续环境伤害（见 ApplySurvivalSlow 注释）。
	int32 EnvironmentZone = 0;
	double EnvLastSampleSeconds = -100.0;
	double EnvZoneEnterSeconds = -100.0;
	/** S45：上一次环境伤害结算时间（深海溺水 / 火山高温，每 EnvDamageIntervalSeconds 一跳）。 */
	double EnvLastDamageSeconds = -100.0;
	/** S45：环境伤害累计次数与最后一次扣血（world.envzone / 报告验证用）。 */
	int32 EnvDamageTicks = 0;
	int32 EnvLastDamageHealthBefore = -1;
	int32 EnvLastDamageHealthAfter = -1;
};
