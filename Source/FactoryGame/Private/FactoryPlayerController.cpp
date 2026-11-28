// world - S7 玩家控制器实现。
#include "FactoryPlayerController.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S8/TechSlice.h"
#include "FactorySim/Core/Sim/PipeNetwork.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/OreGenerator.h"
#include "FactoryAudio.h"
#include "FactoryCharacter.h"
#include "FactoryGameFlow.h"
#include "FactoryGhostPreview.h"
#include "FactoryHelpWidget.h"
#include "FactoryHUDWidget.h"
#include "FactoryInteractionHighlight.h"
#include "FactoryInventoryWidget.h"
#include "FactoryLoadingScreen.h"
#include "FactoryMenuWidget.h"
#include "FactorySaveSlots.h"
#include "FactorySettings.h"
#include "FactoryTerrainBuildOps.h"
#include "FactoryUITheme.h"
#include "FactoryWorldView.h"
#include "SimSubsystem.h"

#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "CoreGlobals.h"
#include "GameFramework/InputSettings.h"
#include "GameFramework/Pawn.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

DEFINE_LOG_CATEGORY_STATIC(LogWorldPC, Log, All);

namespace
{
constexpr float BuildTileSizeCm = static_cast<float>(World::Game::TileSizeCm);
}

AFactoryPlayerController::AFactoryPlayerController()
{
	bShowMouseCursor = false;
	HudWidgetClass = UFactoryHUDWidget::StaticClass();
	// S10.4: 暂停菜单打开时仍要让 Esc/K/L 这类 PlayerController 输入生效。
	bShouldPerformFullTickWhenPaused = true;
}

void AFactoryPlayerController::BeginPlay()
{
	Super::BeginPlay();

	CreateHud();

	// S52：开机加载界面（巨字在平面滑动），盖在标题页/世界之上播完后自毁。
	// -noloadingscreen 可关掉；world.LoadingScreen.Enabled 0 也能关（验收/截图用）。
	if (!FParse::Param(FCommandLine::Get(), TEXT("noloadingscreen")))
	{
		UFactoryLoadingScreen::SpawnForWorld(GetWorld(), 3.2f);
	}

	// S18：进入游戏先明确 GameOnly + 隐藏光标；菜单/面板会再切换。

	// S18：先明确进入游戏态（GameOnly + 隐藏光标）；-menu / 面板 / 建造相机会再切换。
	SetInputMode(FInputModeGameOnly());
	bShowMouseCursor = false;
	if (HudWidget != nullptr)
	{
		HudWidget->SetCrosshairVisible(true);
	}

	// S10.4: 应用持久化设置（窗口/分辨率由命令行覆盖时跳过分辨率），再处理 -menu。
	FactorySettings::Apply(this);
	// S19：把持久化的视角速度/平滑套到本控制器（Apply 里也会调，这里保证顺序与日志）。
	ApplyLookSettings();

	// S18：把「有没有真的绑定 W/S/A/D + 鼠标轴 + 空格」打到日志。
	LogInputSetup();

	if (FParse::Param(FCommandLine::Get(), TEXT("menu")))
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S10.4] -menu: opening main menu"));
		OpenMainMenu();
	}
	else
	{
		SyncInputMode();
	}
}

void AFactoryPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	if (InputComponent == nullptr)
	{
		return;
	}
	// 直接绑键，不依赖 DefaultInput.ini 的 ActionMapping（S5 就没有输入配置）。
	// Minecraft 语义：E=背包 / Q=丢弃（生成可捡回的地面掉落物）/ 右键=交互 / X=拆除。
	// Tab/I 保留为背包备用键（状态机测试/老玩家习惯）。
	InputComponent->BindKey(EKeys::V, IE_Pressed, this, &AFactoryPlayerController::ToggleBuildCamera);
	InputComponent->BindKey(EKeys::R, IE_Pressed, this, &AFactoryPlayerController::RotateBuild);
	InputComponent->BindKey(EKeys::X, IE_Pressed, this, &AFactoryPlayerController::ToggleDemolishMode);
	InputComponent->BindKey(EKeys::Tab, IE_Pressed, this, &AFactoryPlayerController::OnToggleInventoryKey);
	InputComponent->BindKey(EKeys::I, IE_Pressed, this, &AFactoryPlayerController::OnToggleInventoryKey);
	InputComponent->BindKey(EKeys::E, IE_Pressed, this, &AFactoryPlayerController::OnToggleInventoryKey);
	InputComponent->BindKey(EKeys::Escape, IE_Pressed, this, &AFactoryPlayerController::OnEscapePressed);
	InputComponent->BindKey(EKeys::RightMouseButton, IE_Pressed, this, &AFactoryPlayerController::OnInteractPressed);
	InputComponent->BindKey(EKeys::Q, IE_Pressed, this, &AFactoryPlayerController::OnDropItemKey);
	InputComponent->BindKey(EKeys::F, IE_Pressed, this, &AFactoryPlayerController::OnCycleRecipeKey);
	InputComponent->BindKey(EKeys::C, IE_Pressed, this, &AFactoryPlayerController::ToggleThirdPersonCamera);
	InputComponent->BindKey(EKeys::T, IE_Pressed, this, &AFactoryPlayerController::StartNextResearch);
	InputComponent->BindKey(EKeys::N, IE_Pressed, this, &AFactoryPlayerController::OnToggleTechTreeKey);
	InputComponent->BindKey(EKeys::G, IE_Pressed, this, &AFactoryPlayerController::OnMachinePanelKey);
	// 非 F 键：K 快存 / L 快读 / H 帮助 / U 目标折叠（Minecraft 式字母键，不用功能键）。
	InputComponent->BindKey(EKeys::K, IE_Pressed, this, &AFactoryPlayerController::QuickSave);
	InputComponent->BindKey(EKeys::L, IE_Pressed, this, &AFactoryPlayerController::QuickLoad);
	InputComponent->BindKey(EKeys::H, IE_Pressed, this, &AFactoryPlayerController::OnHelpKey);
	InputComponent->BindKey(EKeys::U, IE_Pressed, this, &AFactoryPlayerController::OnGoalFoldKey);
	// 清单 8/9/10：建造栏分类筛选——鼠标滚轮下 / 上切换（不用 F 功能键）。
	InputComponent->BindKey(EKeys::MouseScrollDown, IE_Pressed, this, &AFactoryPlayerController::CycleBuildFilterNext);
	InputComponent->BindKey(EKeys::MouseScrollUp, IE_Pressed, this, &AFactoryPlayerController::CycleBuildFilterPrev);
	InputComponent->BindKey(EKeys::LeftBracket, IE_Pressed, this,
	                        &AFactoryPlayerController::CycleBuildPrev);
	InputComponent->BindKey(EKeys::RightBracket, IE_Pressed, this,
	                        &AFactoryPlayerController::CycleBuildNext);
	InputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this,
	                        &AFactoryPlayerController::OnLeftMousePressed);
	InputComponent->BindKey(EKeys::LeftMouseButton, IE_Released, this,
	                        &AFactoryPlayerController::OnLeftMouseReleased);

	InputComponent->BindKey(EKeys::One, IE_Pressed, this, &AFactoryPlayerController::SelectBuild0);
	InputComponent->BindKey(EKeys::Two, IE_Pressed, this, &AFactoryPlayerController::SelectBuild1);
	InputComponent->BindKey(EKeys::Three, IE_Pressed, this, &AFactoryPlayerController::SelectBuild2);
	InputComponent->BindKey(EKeys::Four, IE_Pressed, this, &AFactoryPlayerController::SelectBuild3);
	InputComponent->BindKey(EKeys::Five, IE_Pressed, this, &AFactoryPlayerController::SelectBuild4);
	InputComponent->BindKey(EKeys::Six, IE_Pressed, this, &AFactoryPlayerController::SelectBuild5);
	InputComponent->BindKey(EKeys::Seven, IE_Pressed, this, &AFactoryPlayerController::SelectBuild6);
	InputComponent->BindKey(EKeys::Eight, IE_Pressed, this, &AFactoryPlayerController::SelectBuild7);
	InputComponent->BindKey(EKeys::Nine, IE_Pressed, this, &AFactoryPlayerController::SelectBuild8);
	InputComponent->BindKey(EKeys::Zero, IE_Pressed, this, &AFactoryPlayerController::SelectBuild9);
}

void AFactoryPlayerController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);

	if (!bBuildCameraActive && InPawn != nullptr)
	{
		SetViewTarget(InPawn);
	}

	// S18 验收要求的日志：possessed=1 pawn=...
	UE_LOG(LogWorldPC, Display,
	       TEXT("[S18][INPUT] possessed=1 pawn=%s pawnClass=%s controller=%s playerInput=%s "
	            "inputComponent=%s"),
	       InPawn != nullptr ? *InPawn->GetName() : TEXT("none"),
	       InPawn != nullptr ? *InPawn->GetClass()->GetName() : TEXT("none"), *GetName(),
	       PlayerInput != nullptr ? *PlayerInput->GetClass()->GetName() : TEXT("none"),
	       InputComponent != nullptr ? *InputComponent->GetClass()->GetName() : TEXT("none"));

	SyncInputMode();
	if (HudWidget != nullptr)
	{
		HudWidget->SetCrosshairVisible(true);
	}
}

void AFactoryPlayerController::PlayerTick(float DeltaTime)
{
	// S19：先把上一帧累计的视角残余按本帧 delta time 平滑地写进 RotationInput。
	// 必须写在 Super::PlayerTick 之前：引擎在那里面 TickPlayerInput（轴回调累计新输入）
	// → UpdateRotation（消费 RotationInput 并 SetControlRotation），TickActor 结束时清零。
	// 这样平滑按真实 dt 收敛，30/60/120 fps 收敛时间一致；轴回调里不做逐帧 SetControlRotation。
	LookFrameDeltaSeconds = FMath::Clamp(DeltaTime, 0.0f, 0.25f);
	FrameAppliedLookYaw = 0.0f;
	FrameAppliedLookPitch = 0.0f;
	ApplySmoothedLook();

	Super::PlayerTick(DeltaTime);

	ApplySurvivalSlow();

	// S19：每帧旋转 delta 日志（world.s19test 打开）。
	if (bLookDeltaLogEnabled)
	{
		LogLookDelta();
	}

	// S18：输入模式随菜单/面板/建造相机变化（关闭 UI 后一定回到 GameOnly）。
	UpdateInputModeIfNeeded();

	// S18：准心每帧从相机做 8 m LineTrace；建造相机下由鼠标格驱动，不走这条。
	UpdateInteraction();

	if (!bBuildCameraActive)
	{
		return;
	}
	FollowPawnWithCamera();

	if (bInventoryOpen || (HudWidget != nullptr && HudWidget->IsAnyOverlayOpen()))
	{
		return;
	}
	if (bFreezeGhostFromMouse)
	{
		return;
	}
	int32 X = 0;
	int32 Y = 0;
	if (GetMouseTile(X, Y))
	{
		UpdateGhostForTile(X, Y);
	}
	else if (GhostPreview != nullptr)
	{
		GhostPreview->HideGhost();
	}
}

// ---------------------------------------------------------------------------
// S18：准心 LineTrace / 高亮 / 左键-E 交互
// ---------------------------------------------------------------------------

void AFactoryPlayerController::UpdateInteraction()
{
	if (HudWidget == nullptr)
	{
		return;
	}
	if (IsMenuOpen() || HudWidget->IsAnyOverlayOpen() || bBuildCameraActive)
	{
		ClearInteractionTarget();
		HudWidget->SetCrosshairVisible(false);
		return;
	}

	HudWidget->SetCrosshairVisible(true);

	FVector ViewLocation = FVector::ZeroVector;
	FRotator ViewRotation = FRotator::ZeroRotator;
	GetPlayerViewPoint(ViewLocation, ViewRotation);
	const FVector End = ViewLocation + ViewRotation.Vector() * InteractionRangeCm;

	FCollisionQueryParams Params(SCENE_QUERY_STAT(S18Interaction), false, this);
	Params.AddIgnoredActor(GetPawn());
	if (InteractionHighlight != nullptr)
	{
		Params.AddIgnoredActor(InteractionHighlight);
	}
	FHitResult Hit;
	if (!GetWorld()->LineTraceSingleByChannel(Hit, ViewLocation, End, ECC_Visibility, Params))
	{
		ClearInteractionTarget();
		return;
	}

	AFactoryWorldView* WorldView = nullptr;
	for (TActorIterator<AFactoryWorldView> It(GetWorld()); It; ++It)
	{
		WorldView = *It;
		break;
	}

	USimSubsystem* Sim = USimSubsystem::Get(this);
	const World::Sim::SimWorld* World =
	    (Sim != nullptr && Sim->IsRuntimeReady()) ? &Sim->GetRuntime().GetWorld() : nullptr;

	const int32 HitTileX = FMath::FloorToInt(Hit.ImpactPoint.X / BuildTileSizeCm);
	const int32 HitTileY = FMath::FloorToInt(Hit.ImpactPoint.Y / BuildTileSizeCm);

	EFactoryInteractKind NewKind = EFactoryInteractKind::None;
	int32 NewTileX = HitTileX;
	int32 NewTileY = HitTileY;
	FString NewName;
	FString NewHint;
	FVector NewLocation = Hit.ImpactPoint;
	FVector NewExtent(50.0f, 50.0f, 50.0f);
	float NewDistance = 0.0f;
	bool bNewInRange = false;

	// 1) 机器：先按命中格，再按命中点在碰撞盒里的哪台机器（斜边/侧面命中）。
	const World::Sim::Machine* Machine =
	    World != nullptr ? World->FindMachineAt(HitTileX, HitTileY) : nullptr;
	if (Machine == nullptr && WorldView != nullptr)
	{
		int32 MachineX = 0;
		int32 MachineY = 0;
		if (WorldView->FindMachineAtWorldLocation(Hit.ImpactPoint, MachineX, MachineY))
		{
			Machine = World->FindMachineAt(MachineX, MachineY);
		}
	}
	if (Machine != nullptr)
	{
		NewKind = EFactoryInteractKind::Machine;
		NewTileX = Machine->X;
		NewTileY = Machine->Y;
		NewName = FactoryUI::MachineName(Machine->DefId);
		NewHint = TEXT("打开机器面板");
		const int32 Width = FMath::Max(1, Machine->EffectiveWidth());
		const int32 Height = FMath::Max(1, Machine->EffectiveHeight());
		const float Ground = Sim != nullptr
		                         ? static_cast<float>(Sim->GetRuntime().GroundHeightCm(
		                               Machine->X + Width / 2, Machine->Y + Height / 2))
		                         : 0.0f;
		NewLocation = FVector(Machine->X * BuildTileSizeCm + Width * BuildTileSizeCm * 0.5f,
		                      Machine->Y * BuildTileSizeCm + Height * BuildTileSizeCm * 0.5f,
		                      Ground);
		NewExtent = FVector(Width * BuildTileSizeCm * 0.5f, Height * BuildTileSizeCm * 0.5f,
		                    Machine->Kind == World::Data::MachineKind::Wall ? 125.0f : 60.0f);
		bNewInRange = IsWithinInteractionRange(NewTileX, NewTileY);
	}
	else
	{
		// 1.5) 地面掉落物：优先于机器/POI（Q 丢的东西要能被右键捡起）。命中格附近 1 格内找。
		if (World != nullptr)
		{
			const World::Sim::EntityId DroppedId =
			    World->FindNearestDroppedItem(HitTileX, HitTileY, 1);
			if (DroppedId != World::Sim::InvalidEntityId)
			{
				const World::Sim::DroppedItem* Dropped = nullptr;
				for (const World::Sim::DroppedItem& Candidate : World->DroppedItems())
				{
					if (Candidate.Id == DroppedId)
					{
						Dropped = &Candidate;
						break;
					}
				}
				if (Dropped != nullptr)
				{
					NewKind = EFactoryInteractKind::DroppedItem;
					InteractDroppedItemId = DroppedId; // EntityId(uint32) 隐式收敛到 uint32
					NewTileX = Dropped->X;
					NewTileY = Dropped->Y;
					NewName = FactoryUI::ItemName(Dropped->ItemId);
					NewHint = FString::Printf(TEXT("拾起 ×%u"), static_cast<unsigned>(Dropped->Count));
					const float Ground = static_cast<float>(
					    Sim->GetRuntime().GroundHeightCm(Dropped->X, Dropped->Y));
					NewLocation = FVector(Dropped->X * BuildTileSizeCm + BuildTileSizeCm * 0.5f,
					                      Dropped->Y * BuildTileSizeCm + BuildTileSizeCm * 0.5f,
					                      Ground + 18.0f);
					NewExtent = FVector(30.0f, 30.0f, 30.0f);
					bNewInRange = IsWithinInteractionRange(NewTileX, NewTileY);
				}
			}
		}
		if (NewKind != EFactoryInteractKind::DroppedItem)
		{
		// 2) POI：命中点 3 m 内有 POI 的可交互中心。POI 不是机器，用距离而不是格子。
		FVector PoiCenter = FVector::ZeroVector;
		FString PoiName;
		FVector PoiExtent = FVector::ZeroVector;
		World::WorldGen::OreType OreType = World::WorldGen::OreType::Magnetite;
		std::int32_t OreReserve = 0;
		if (WorldView != nullptr &&
		    WorldView->FindPoiNearLocation(Hit.ImpactPoint, 300.0f, PoiCenter, PoiName, PoiExtent))
		{
			NewKind = EFactoryInteractKind::Poi;
			NewName = PoiName;
			NewHint = TEXT("搜刮");
			NewLocation = PoiCenter;
			NewExtent = PoiExtent;
			if (const APawn* MyPawn = GetPawn())
			{
				NewDistance = FVector::Dist2D(MyPawn->GetActorLocation(), PoiCenter);
				bNewInRange = NewDistance <= 600.0f;
			}
		}
		else if (Sim != nullptr && Sim->IsRuntimeReady() &&
		         Sim->GetOreField().TryGetOreAt(HitTileX, HitTileY, OreType, &OreReserve))
		{
			// 3) 矿脉：命中地面后查 OreField（只读，不扣储量）。OreType 只留在本地变量里，
			// 不进 HUD 文本（R7：扫描不再直接报矿种）。
			// 玩家看到的是「矿脉信号」强弱（由储量分档：强 ≥4000 / 中 ≥1800 / 弱），
			// 矿种要等采矿机产出第一件矿石后，在机器面板里确认（FactoryMachinePanelWidget）。
			NewKind = EFactoryInteractKind::Ore;
			NewName = FactoryUI::OreSurveyName(OreReserve);
			NewHint = FactoryUI::OreSurveyHint();
			const float Ground = static_cast<float>(
			    Sim->GetRuntime().GroundHeightCm(HitTileX, HitTileY));
			NewLocation = FVector(HitTileX * BuildTileSizeCm + BuildTileSizeCm * 0.5f,
			                      HitTileY * BuildTileSizeCm + BuildTileSizeCm * 0.5f, Ground + 25.0f);
			NewExtent = FVector(50.0f, 50.0f, 30.0f);
			bNewInRange = IsWithinInteractionRange(HitTileX, HitTileY);
		}
		else if (const World::Sim::PipeNode* PipeNode =
		             World != nullptr ? World->FindPipeAt(HitTileX, HitTileY) : nullptr)
		{
			NewKind = EFactoryInteractKind::Pipe;
			// 只有机器接口（MachinePort）能看到送料面板；普通管段/接头/泵只提示可拆除。
			const bool bMachinePort = PipeNode->Kind == World::Sim::PipeNodeKind::MachinePort;
			NewName = bMachinePort ? TEXT("机器接口") : TEXT("管道");
			NewHint = bMachinePort ? TEXT("可拆除 · 查看送料接口") : TEXT("可拆除");
			const float Ground = static_cast<float>(
			    Sim->GetRuntime().GroundHeightCm(HitTileX, HitTileY));
			NewLocation = FVector(HitTileX * BuildTileSizeCm + 50.0f,
			                      HitTileY * BuildTileSizeCm + 50.0f, Ground + 30.0f);
			NewExtent = FVector(50.0f, 50.0f, 35.0f);
			bNewInRange = IsWithinInteractionRange(HitTileX, HitTileY);
		}
		else if (World != nullptr && World->FindBeltAt(HitTileX, HitTileY) != nullptr)
		{
			NewKind = EFactoryInteractKind::Belt;
			NewName = TEXT("传送带");
			NewHint = TEXT("可拆除 · 旧存档遗留物");
			const float Ground = static_cast<float>(
			    Sim->GetRuntime().GroundHeightCm(HitTileX, HitTileY));
			NewLocation = FVector(HitTileX * BuildTileSizeCm + 50.0f,
			                      HitTileY * BuildTileSizeCm + 50.0f, Ground + 12.0f);
			NewExtent = FVector(50.0f, 50.0f, 12.0f);
			bNewInRange = IsWithinInteractionRange(HitTileX, HitTileY);
		}
		} // if (NewKind != DroppedItem)
	}

	if (NewKind == EFactoryInteractKind::None)
	{
		ClearInteractionTarget();
		return;
	}

	if (!bNewInRange)
	{
		NewHint = FString::Printf(TEXT("距离超过 %.0f m —— 走近一点"),
		                          InteractionRangeCm / 100.0f);
	}

	const FLinearColor Color = !bNewInRange
	                               ? FLinearColor(1.0f, 0.28f, 0.22f, 1.0f)
	                               : (NewKind == EFactoryInteractKind::Machine
	                                      ? FLinearColor(0.05f, 0.90f, 1.0f, 1.0f)
	                                      : (NewKind == EFactoryInteractKind::Ore
	                                             ? FLinearColor(0.45f, 1.0f, 0.55f, 1.0f)
	                                             : (NewKind == EFactoryInteractKind::Poi
	                                                    ? FLinearColor(1.0f, 0.72f, 0.20f, 1.0f)
	                                                    : FLinearColor(0.72f, 0.82f, 1.0f, 1.0f))));

	InteractKind = NewKind;
	InteractTileX = NewTileX;
	InteractTileY = NewTileY;
	InteractTargetName = NewName;
	InteractHint = NewHint;
	InteractLocation = NewLocation;
	InteractExtent = NewExtent;
	InteractDistanceCm = NewDistance;
	bHasInteractTarget = true;
	bInteractInRange = bNewInRange;

	HudWidget->SetInteractionTarget(NewName, NewHint, Color);
	UpdateHighlightForTarget();

	const FString Key = FString::Printf(TEXT("%d:%d:%d:%d"), static_cast<int32>(NewKind), NewTileX,
	                                    NewTileY, bNewInRange ? 1 : 0);
	if (Key != LastInteractKey)
	{
		LastInteractKey = Key;
		UE_LOG(LogWorldPC, Display,
		       TEXT("[S18][INTERACT] target=%s kind=%d tile=(%d,%d) inRange=%d hint=\"%s\""),
		       *NewName, static_cast<int32>(NewKind), NewTileX, NewTileY, bNewInRange ? 1 : 0,
		       *NewHint);
	}
}

void AFactoryPlayerController::ClearInteractionTarget()
{
	bHasInteractTarget = false;
	InteractKind = EFactoryInteractKind::None;
	InteractTargetName.Reset();
	InteractHint.Reset();
	LastInteractKey.Reset();
	if (InteractionHighlight != nullptr)
	{
		InteractionHighlight->HideHighlight();
	}
	if (HudWidget != nullptr)
	{
		HudWidget->ClearInteractionTarget();
	}
}

void AFactoryPlayerController::EnsureHighlightActor()
{
	if (InteractionHighlight != nullptr)
	{
		return;
	}
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return;
	}
	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	InteractionHighlight =
	    World->SpawnActor<AFactoryInteractionHighlight>(AFactoryInteractionHighlight::StaticClass(),
	                                                   FTransform::Identity, Params);
}

void AFactoryPlayerController::UpdateHighlightForTarget()
{
	EnsureHighlightActor();
	if (InteractionHighlight == nullptr)
	{
		return;
	}
	if (!bHasInteractTarget)
	{
		InteractionHighlight->HideHighlight();
		return;
	}
	// 金色平面描边：所有目标统一金色；超出交互距离时强度降到 45%（仍可见，但提示不可交互）。
	InteractionHighlight->SetHighlightColor(FLinearColor(1.0f, 0.78f, 0.22f, 1.0f));
	InteractionHighlight->SetHighlightStrength(bInteractInRange ? 1.0f : 0.45f);

	if (InteractKind == EFactoryInteractKind::Machine)
	{
		for (TActorIterator<AFactoryWorldView> It(GetWorld()); It; ++It)
		{
			UStaticMesh* Mesh = nullptr;
			FTransform Transform = FTransform::Identity;
			if (It->GetMachineRenderInfo(InteractTileX, InteractTileY, Mesh, Transform))
			{
				InteractionHighlight->ShowMesh(Mesh, Transform, 1.035f);
			}
			else
			{
				InteractionHighlight->ShowBox(
				    FBox(InteractLocation - InteractExtent, InteractLocation + InteractExtent));
			}
			return;
		}
	}
	InteractionHighlight->ShowBox(
	    FBox(InteractLocation - InteractExtent, InteractLocation + InteractExtent));
}

void AFactoryPlayerController::FocusOreOnTile(int32 TileX, int32 TileY)
{
	EnterBuildCamera();
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim != nullptr && Sim->GetBuildSystem() != nullptr)
	{
		// 采矿机 = S1 item 23 / MachineDef 0（S7 起采矿走「在矿脉上放采矿机」）。
		Sim->GetBuildSystem()->SelectBuildingItem(23);
	}
	if (HudWidget != nullptr && HudWidget->GetInventoryPanel() != nullptr &&
	    Sim != nullptr && Sim->GetBuildSystem() != nullptr)
	{
		HudWidget->GetInventoryPanel()->SetSelectedHotbar(
		    Sim->GetBuildSystem()->GetSelectedIndex());
	}
	UpdateGhostForTile(TileX, TileY);
	if (HudWidget != nullptr)
	{
		HudWidget->ShowToast(TEXT("矿脉：已选中采矿机 —— 左键放置（Esc 退出建造视角）"), 4.5f);
	}
	UE_LOG(LogWorldPC, Display,
	       TEXT("[S18][INTERACT] ore selected at (%d,%d): miner build item 23, build camera ON"),
	       TileX, TileY);
}

bool AFactoryPlayerController::TryInteractWithTarget()
{
	if (!bHasInteractTarget)
	{
		return false;
	}
	if (!bInteractInRange)
	{
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(InteractHint, 3.0f);
		}
		return false;
	}

	switch (InteractKind)
	{
	case EFactoryInteractKind::Machine:
	{
		const bool bOpened = OpenMachinePanelAt(InteractTileX, InteractTileY);
		UE_LOG(LogWorldPC, Display, TEXT("[S18][INTERACT] machine (%d,%d) open=%d"),
		       InteractTileX, InteractTileY, bOpened ? 1 : 0);
		return bOpened;
	}
	case EFactoryInteractKind::Ore:
		FocusOreOnTile(InteractTileX, InteractTileY);
		return true;
	case EFactoryInteractKind::Poi:
	{
		if (APawn* MyPawn = GetPawn())
		{
			for (TActorIterator<AFactoryWorldView> It(GetWorld()); It; ++It)
			{
				FString Toast;
				FString LogLine;
				std::uint16_t ItemId = World::Data::InvalidId;
				std::int32_t ItemCount = 0;
				if (It->TryLootNearestPoi(MyPawn->GetActorLocation(), Toast, ItemId, ItemCount,
				                          LogLine))
				{
					if (HudWidget != nullptr)
					{
						HudWidget->ShowToast(Toast, 4.5f);
					}
					UE_LOG(LogWorldPC, Display, TEXT("[S18][INTERACT] POI loot: %s"), *Toast);
					RefreshInteractionTarget();
					return true;
				}
			}
		}
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(TEXT("POI：走近到 6 m 内再点右键"), 3.0f);
		}
		return false;
	}
	case EFactoryInteractKind::DroppedItem:
	{
		USimSubsystem* Sim = USimSubsystem::Get(this);
		if (Sim == nullptr || !Sim->IsRuntimeReady())
		{
			return false;
		}
		World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
		std::uint16_t OutItem = World::Data::InvalidId;
		std::uint16_t OutCount = 0;
		if (!World.PickUpDroppedItem(InteractDroppedItemId, OutItem, OutCount))
		{
			return false; // 已被捡走（transient 态，双帧竞争）
		}
		Sim->GetRuntime().GetInventory().AddItem(OutItem, OutCount);
		const FString Toast = FString::Printf(TEXT("拾起 %s ×%u"),
		                                      *FactoryUI::ItemName(OutItem),
		                                      static_cast<unsigned>(OutCount));
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(Toast, 3.0f);
			HudWidget->RefreshFromSimulation();
		}
		UE_LOG(LogWorldPC, Display, TEXT("[S18][INTERACT] picked up dropped item %u x%u"),
		       static_cast<unsigned>(OutItem), static_cast<unsigned>(OutCount));
		RefreshInteractionTarget();
		return true;
	}
	case EFactoryInteractKind::Pipe:
	case EFactoryInteractKind::Belt:
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(InteractHint, 4.0f);
		}
		return true;
	default:
		return false;
	}
}

void AFactoryPlayerController::DebugInteract()
{
	RefreshInteractionTarget();
	TryInteractWithTarget();
	if (HudWidget != nullptr)
	{
		HudWidget->RefreshFromSimulation();
	}
}

void AFactoryPlayerController::RefreshInteractionTarget()
{
	UpdateInteraction();
}

FString AFactoryPlayerController::GetInteractionStatusLine() const
{
	return FString::Printf(
	    TEXT("target=%s kind=%d tile=(%d,%d) inRange=%d highlight=%d crosshair=%d input=%s "
	         "cursor=%d"),
	    bHasInteractTarget ? *InteractTargetName : TEXT("none"), static_cast<int32>(InteractKind),
	    InteractTileX, InteractTileY, bInteractInRange ? 1 : 0,
	    InteractionHighlight != nullptr && InteractionHighlight->IsHighlightVisible() ? 1 : 0,
	    IsCrosshairActive() ? 1 : 0, *ComputeInputModeName(), bShowMouseCursor ? 1 : 0);
}

FString AFactoryPlayerController::GetInputModeName() const
{
	return ComputeInputModeName();
}

bool AFactoryPlayerController::IsCrosshairActive() const
{
	return HudWidget != nullptr && HudWidget->IsCrosshairVisible();
}

bool AFactoryPlayerController::IsInteractionHighlightVisible() const
{
	return InteractionHighlight != nullptr && InteractionHighlight->IsHighlightVisible();
}

void AFactoryPlayerController::ToggleThirdPersonCamera()
{
	if (IsMenuOpen() || (HudWidget != nullptr && HudWidget->IsAnyOverlayOpen()))
	{
		return;
	}
	if (bBuildCameraActive)
	{
		LeaveBuildCamera();
	}
	AFactoryCharacter* MyCharacter = Cast<AFactoryCharacter>(GetPawn());
	if (MyCharacter == nullptr)
	{
		return;
	}
	const bool bNewActive = !MyCharacter->IsThirdPersonActive();
	MyCharacter->SetThirdPersonActive(bNewActive);
	SetViewTargetWithBlend(MyCharacter, 0.15f);
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S18][CAMERA] third person toggled: active=%d pawn=%s"),
	       bNewActive ? 1 : 0, *MyCharacter->GetName());
}

bool AFactoryPlayerController::IsThirdPersonCameraActive() const
{
	const AFactoryCharacter* MyCharacter = Cast<AFactoryCharacter>(GetPawn());
	return MyCharacter != nullptr && MyCharacter->IsThirdPersonActive();
}

void AFactoryPlayerController::FollowPawnWithCamera()
{
	AFactoryCharacter* MyCharacter = Cast<AFactoryCharacter>(GetPawn());
	if (MyCharacter == nullptr)
	{
		return;
	}
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	// 相机跟着 Pawn 的 XY 走（WASD 平移视角），Z 由地形 + 建造相机高度决定。
	const FVector Focus = MyCharacter->GetActorLocation();
	const float Ground = static_cast<float>(
	    Sim->GetRuntime().GroundHeightCm(FMath::FloorToInt(Focus.X / BuildTileSizeCm),
	                                     FMath::FloorToInt(Focus.Y / BuildTileSizeCm)));
	MyCharacter->UpdateBuildCamera(FVector(Focus.X, Focus.Y, 0.0f), Ground, BuildCameraHeightCm);
}

void AFactoryPlayerController::CreateHud()
{
	if (!IsLocalController() || HudWidget != nullptr)
	{
		return;
	}
	if (!FSlateApplication::IsInitialized())
	{
		UE_LOG(LogWorldPC, Warning, TEXT("[S5] HUD skipped: Slate is not initialized (headless?)"));
		return;
	}

	TSubclassOf<UFactoryHUDWidget> WidgetClass = HudWidgetClass;
	if (WidgetClass == nullptr)
	{
		WidgetClass = UFactoryHUDWidget::StaticClass();
	}
	HudWidget = CreateWidget<UFactoryHUDWidget>(this, WidgetClass);
	if (HudWidget != nullptr)
	{
		HudWidget->AddToViewport(0);
		UE_LOG(LogWorldPC, Display, TEXT("[S5] HUD widget created"));
	}
	else
	{
		UE_LOG(LogWorldPC, Error, TEXT("[S5] failed to create HUD widget"));
	}
}

UFactoryHUDWidget* AFactoryPlayerController::EnsureHudForSelfCheck()
{
	if (HudWidget != nullptr)
	{
		return HudWidget;
	}
	// S21: -run=SelfCheck has no Slate viewport and no ULocalPlayer, so CreateHud()
	// deliberately skips. UUserWidget refuses an owning PlayerController without an
	// attached UPlayer, but a World-owned widget is legal; BuildLayout runs in
	// NativeOnInitialized, so the 4 blocks / text getters are real evidence.
	// (The HUD itself is null-player safe: RefreshFromSimulation falls back to `this`.)
	TSubclassOf<UFactoryHUDWidget> WidgetClass = HudWidgetClass;
	if (WidgetClass == nullptr)
	{
		WidgetClass = UFactoryHUDWidget::StaticClass();
	}
	if (UWorld* World = GetWorld())
	{
		HudWidget = CreateWidget<UFactoryHUDWidget>(World, WidgetClass);
	}
	if (HudWidget == nullptr)
	{
		HudWidget = CreateWidget<UFactoryHUDWidget>(this, WidgetClass);
	}
	if (HudWidget != nullptr)
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S21] headless HUD widget created for self check"));
	}
	else
	{
		UE_LOG(LogWorldPC, Error, TEXT("[S21] headless HUD widget creation failed"));
	}
	return HudWidget;
}

void AFactoryPlayerController::CreateMenuWidget()
{
	if (MenuWidget != nullptr || !IsLocalController())
	{
		return;
	}
	if (!FSlateApplication::IsInitialized())
	{
		UE_LOG(LogWorldPC, Warning, TEXT("[S10.4] menu skipped: Slate is not initialized (headless?)"));
		return;
	}
	MenuWidget = CreateWidget<UFactoryMenuWidget>(this, UFactoryMenuWidget::StaticClass());
	if (MenuWidget != nullptr)
	{
		MenuWidget->AddToViewport(10); // 高于 HUD(0)：暂停菜单盖住 HUD，但 HUD 仍被绘制
		UE_LOG(LogWorldPC, Display, TEXT("[S10.4] menu widget created (ZOrder=10)"));
	}
	else
	{
		UE_LOG(LogWorldPC, Error, TEXT("[S10.4] failed to create menu widget"));
	}
}

void AFactoryPlayerController::PrepareMenuTransition()
{
	// S30：菜单状态优先于背包/建造。打开任何菜单页前先清场，
	// 保证同一时刻只有一个可见面板、输入只被一个 UI 抢。
	if (HelpWidget != nullptr && HelpWidget->IsOpen())
	{
		HelpWidget->SetOpen(false);
	}
	bMenuSuspendedForHelp = false;
	if (MenuWidget != nullptr && MenuWidget->IsOpen())
	{
		// 帮助曾把菜单临时隐藏；打开新的菜单页前恢复可见（ShowScreen 会切页）。
		MenuWidget->SetVisibility(ESlateVisibility::Visible);
	}
	CloseHudPanels();
	LeaveBuildCameraInternal();
}

void AFactoryPlayerController::OpenMainMenu()
{
	PrepareMenuTransition();
	CreateMenuWidget();
	if (MenuWidget != nullptr)
	{
		MenuWidget->OpenMainMenu();
	}
	SyncUIState(TEXT("OpenMainMenu"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S10.4] main menu requested: open=%d state=%s"),
	       IsMenuOpen() ? 1 : 0, *GetUIStateName());
}

void AFactoryPlayerController::OpenPauseMenu()
{
	PrepareMenuTransition();
	CreateMenuWidget();
	if (MenuWidget != nullptr)
	{
		MenuWidget->OpenPauseMenu();
	}
	SyncUIState(TEXT("OpenPauseMenu"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S10.4] pause menu requested: open=%d paused=%d state=%s"),
	       IsMenuOpen() ? 1 : 0, IsPauseMenuOpen() ? 1 : 0, *GetUIStateName());
}

void AFactoryPlayerController::OpenSettingsMenu()
{
	PrepareMenuTransition();
	CreateMenuWidget();
	if (MenuWidget != nullptr)
	{
		MenuWidget->OpenSettings(MenuWidget->GetScreen() == EFactoryMenuScreen::Pause ? EFactoryMenuScreen::Pause
		                                                                              : EFactoryMenuScreen::Main);
	}
	SyncUIState(TEXT("OpenSettingsMenu"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S10.4] settings requested: open=%d state=%s"),
	       IsMenuOpen() ? 1 : 0, *GetUIStateName());
}

void AFactoryPlayerController::OpenSaveMenu()
{
	PrepareMenuTransition();
	CreateMenuWidget();
	if (MenuWidget != nullptr)
	{
		MenuWidget->OpenSaveMenu();
	}
	SyncUIState(TEXT("OpenSaveMenu"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S13.2] save panel requested: open=%d screen=%s state=%s"),
	       IsMenuOpen() ? 1 : 0,
	       MenuWidget != nullptr ? *MenuWidget->GetScreenName() : TEXT("none"), *GetUIStateName());
}

void AFactoryPlayerController::OpenLoadMenu()
{
	PrepareMenuTransition();
	CreateMenuWidget();
	if (MenuWidget != nullptr)
	{
		MenuWidget->OpenLoadMenu();
	}
	SyncUIState(TEXT("OpenLoadMenu"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S13.2] load panel requested: open=%d screen=%s state=%s"),
	       IsMenuOpen() ? 1 : 0,
	       MenuWidget != nullptr ? *MenuWidget->GetScreenName() : TEXT("none"), *GetUIStateName());
}

void AFactoryPlayerController::CloseMenu()
{
	if (HelpWidget != nullptr && HelpWidget->IsOpen())
	{
		HelpWidget->SetOpen(false);
	}
	bMenuSuspendedForHelp = false;
	if (MenuWidget != nullptr)
	{
		MenuWidget->CloseMenus();
	}
	SyncUIState(TEXT("CloseMenu"));
	SyncInputMode();
}

bool AFactoryPlayerController::IsMenuOpen() const
{
	return MenuWidget != nullptr && MenuWidget->IsOpen();
}

bool AFactoryPlayerController::IsPauseMenuOpen() const
{
	return MenuWidget != nullptr && MenuWidget->IsOpen() &&
	       MenuWidget->GetScreen() == EFactoryMenuScreen::Pause;
}

bool AFactoryPlayerController::HandleMenuEscape()
{
	if (MenuWidget == nullptr || !MenuWidget->IsOpen())
	{
		return false;
	}
	if (MenuWidget->GetScreen() == EFactoryMenuScreen::Settings)
	{
		// S22：Minecraft 式语义 —— 设置页 Esc = Done：保存并返回上一级，不做取消/还原。
		MenuWidget->ConfirmSettingsAndBack();
		SyncInputMode();
		UE_LOG(LogWorldPC, Display,
		       TEXT("[S22] ESC = Done: settings saved, back to %s"),
		       MenuWidget->IsOpen() ? *MenuWidget->GetScreenName() : TEXT("none"));
		return true;
	}
	// S13.2：存档/读档子面板 Esc = 返回暂停菜单（清掉待确认），不直接关闭菜单。
	if (MenuWidget->IsSlotSubScreen())
	{
		MenuWidget->BackToPauseMenu();
		SyncInputMode();
		UE_LOG(LogWorldPC, Display, TEXT("[S13.2] ESC: slot panel -> pause menu"));
		return true;
	}
	// S14：暂停菜单 Esc = 继续游戏，必须回到 Playing（不能只关 UI 留下暂停世界）。
	if (MenuWidget->GetScreen() == EFactoryMenuScreen::Pause)
	{
		CloseMenu();
		if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
		{
			Flow->RequestResume(TEXT("esc resume"));
		}
		UE_LOG(LogWorldPC, Display, TEXT("[S14] ESC: pause menu closed, game resumed via flow"));
		return true;
	}
	// S14：主菜单 Esc 不关闭菜单（避免出现「主菜单已关但状态机仍是 MainMenu」）。
	UE_LOG(LogWorldPC, Display, TEXT("[S14] ESC: main menu stays open (use 新游戏/继续/退出)"));
	return true;
}

void AFactoryPlayerController::SimulateEscape()
{
	OnEscapePressed();
}

void AFactoryPlayerController::ToggleBuildCamera()
{
	// S30：V 只在 Gameplay ↔ BuildMode 之间切换。菜单打开时明确拒绝并提示；
	// 背包/科技树/机器面板打开时先关闭它们，再进建造（一次状态迁移，不闪回 Gameplay）。
	if (IsMenuOpen())
	{
		ShowUIHint(TEXT("菜单打开时不能进入建造视角（先按 Esc 关闭菜单）"));
		UE_LOG(LogWorldPC, Display, TEXT("UI: V ignored (menu open, state=%s)"), *GetUIStateName());
		return;
	}
	if (IsHelpOpen())
	{
		CloseHelp();
		if (IsMenuOpen())
		{
			return;
		}
	}
	if (bBuildCameraActive)
	{
		LeaveBuildCamera();
		return;
	}
	if (CloseHudPanels())
	{
		ShowUIHint(TEXT("已关闭面板，进入建造视角"));
	}
	EnterBuildCamera();
}

bool AFactoryPlayerController::EnterBuildCameraInternal()
{
	AFactoryCharacter* MyCharacter = Cast<AFactoryCharacter>(GetPawn());
	if (MyCharacter == nullptr)
	{
		UE_LOG(LogWorldPC, Warning, TEXT("[S14] build camera: pawn is not AFactoryCharacter"));
		return false;
	}

	const FVector Focus = MyCharacter->GetActorLocation();
	float Ground = 0.0f;
	if (const USimSubsystem* Sim = USimSubsystem::Get(this))
	{
		if (Sim->IsRuntimeReady())
		{
			Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(
			    FMath::FloorToInt(Focus.X / BuildTileSizeCm),
			    FMath::FloorToInt(Focus.Y / BuildTileSizeCm)));
		}
	}
	MyCharacter->SetBuildCameraActive(true);
	MyCharacter->UpdateBuildCamera(FVector(Focus.X, Focus.Y, 0.0F), Ground, BuildCameraHeightCm);

	SetViewTargetWithBlend(MyCharacter, 0.15f);
	bBuildCameraActive = true;
	EnsureGhostPreview();
	return true;
}

void AFactoryPlayerController::EnterBuildCamera()
{
	if (IsMenuOpen())
	{
		ShowUIHint(TEXT("菜单打开时不能进入建造视角（先按 Esc 关闭菜单）"));
		UE_LOG(LogWorldPC, Display, TEXT("UI: EnterBuildCamera ignored (menu open)"));
		return;
	}
	if (IsHelpOpen())
	{
		CloseHelp();
		if (IsMenuOpen())
		{
			return;
		}
	}
	if (bBuildCameraActive)
	{
		return;
	}
	CloseHudPanels();
	if (!EnterBuildCameraInternal())
	{
		return;
	}
	// S30：一次迁移 BuildMode，并同步输入模式/光标。
	SyncUIState(TEXT("EnterBuildCamera"));
	SyncInputMode();

	UE_LOG(LogWorldPC, Display, TEXT("[S14] build camera ON (SpringArm height=%.0f) state=%s"),
	       BuildCameraHeightCm, *GetUIStateName());
}

void AFactoryPlayerController::LeaveBuildCameraInternal()
{
	bBuildCameraActive = false;
	bDemolishMode = false;
	bLeftMouseDown = false;
	if (GhostPreview != nullptr)
	{
		GhostPreview->HideGhost();
	}
	if (AFactoryCharacter* MyCharacter = Cast<AFactoryCharacter>(GetPawn()))
	{
		MyCharacter->SetBuildCameraActive(false);
		SetViewTargetWithBlend(MyCharacter, 0.15f);
	}
}

void AFactoryPlayerController::LeaveBuildCamera()
{
	if (!bBuildCameraActive)
	{
		return;
	}
	LeaveBuildCameraInternal();
	SyncUIState(TEXT("LeaveBuildCamera"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S14] build camera OFF state=%s"), *GetUIStateName());
}

// ---------------------------------------------------------------------------
// S19：视角灵敏度 / 平滑
//
// 数据流（不再每帧直接 SetControlRotation）：
//   MouseX/MouseY → 引擎 AxisConfig(0.07°/count) → BindAxis("Turn"/"LookUp")
//   → AddLookInput：乘「视角速度」倍率（0.2–3.0）→ 累计到 Pending
//   → PlayerTick 最前面 ApplySmoothedLook：按 delta time 的指数平滑（tau = 6 ms × 等级）
//   → APlayerController::AddYawInput/AddPitchInput 写 RotationInput
//   → 引擎 Super::PlayerTick → UpdateRotation → SetControlRotation。
// 平滑等级 0 = 关，轴回调里立刻写 RotationInput（与 S18 行为一致，无额外一帧延迟）。
// 平滑 > 0 时每帧只应用残余的一部分：慢速移动把量化台阶摊到连续几帧（无台阶感），
// 快速甩动只有 6–60 ms 时间常数（不粘滞），总旋转量与帧率无关。
// ---------------------------------------------------------------------------

void AFactoryPlayerController::AddLookInput(float YawDegrees, float PitchDegrees)
{
	if (IsLookInputIgnored())
	{
		return;
	}

	const float Speed = FMath::Clamp(LookSpeedScale, FactorySettings::LookSpeedMin,
	                                 FactorySettings::LookSpeedMax);
	// 灵敏度乘在最终 delta 上（引擎轴灵敏度始终是 0.07°/count 基准）。
	const float Yaw = YawDegrees * Speed;
	// S22：反转 Y 只翻转俯仰方向，偏航不动。
	const float Pitch = PitchDegrees * Speed * (bInvertYEnabled ? -1.0f : 1.0f);
	if (FMath::IsNearlyZero(Yaw) && FMath::IsNearlyZero(Pitch))
	{
		return;
	}

	if (LookSmoothingLevel <= 0.0f)
	{
		// 不平滑：轴回调发生在 UpdateRotation 之前，这里写 = 本帧生效。
		AddYawInput(Yaw);
		AddPitchInput(Pitch);
		LookAppliedYawTotal += Yaw;
		FrameAppliedLookYaw += Yaw;
		FrameAppliedLookPitch += Pitch;
		++LookApplyFrames;
		return;
	}

	// 平滑：先累计，由 PlayerTick 开头按 dt 收敛。
	PendingLookYaw += Yaw;
	PendingLookPitch += Pitch;
}

void AFactoryPlayerController::ApplySmoothedLook()
{
	// 等级 0 时轴回调已经直接应用，这里只需清掉可能的残余。
	if (LookSmoothingLevel <= 0.0f)
	{
		if (!FMath::IsNearlyZero(PendingLookYaw) || !FMath::IsNearlyZero(PendingLookPitch))
		{
			ResetPendingLook();
		}
		return;
	}
	if (FMath::IsNearlyZero(PendingLookYaw) && FMath::IsNearlyZero(PendingLookPitch))
	{
		return;
	}
	if (IsLookInputIgnored())
	{
		ResetPendingLook();
		return;
	}
	const float Dt = LookFrameDeltaSeconds;
	if (Dt <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	// dt 正确的指数平滑：alpha = 1 - exp(-dt/tau)。同样 60 ms 时间常数，
	// 30 fps 一次收 42%、120 fps 一次收 13%，按秒计的收敛速度一致。
	const float Tau = FMath::Max(0.001f, LookSmoothingTimeConstantMs / 1000.0f);
	const float Alpha = 1.0f - FMath::Exp(-Dt / Tau);

	float ApplyYaw = PendingLookYaw * Alpha;
	float ApplyPitch = PendingLookPitch * Alpha;
	// 残余小到看不出来就一次收干净（指数平滑的尾巴是无穷的）。
	constexpr float LookEpsilonDegrees = 0.002f;
	if (FMath::Abs(PendingLookYaw - ApplyYaw) < LookEpsilonDegrees)
	{
		ApplyYaw = PendingLookYaw;
	}
	if (FMath::Abs(PendingLookPitch - ApplyPitch) < LookEpsilonDegrees)
	{
		ApplyPitch = PendingLookPitch;
	}

	PendingLookYaw -= ApplyYaw;
	PendingLookPitch -= ApplyPitch;
	AddYawInput(ApplyYaw);
	AddPitchInput(ApplyPitch);
	LookAppliedYawTotal += ApplyYaw;
	FrameAppliedLookYaw += ApplyYaw;
	FrameAppliedLookPitch += ApplyPitch;
	++LookApplyFrames;
}

void AFactoryPlayerController::ResetPendingLook()
{
	PendingLookYaw = 0.0f;
	PendingLookPitch = 0.0f;
}

float AFactoryPlayerController::GetPendingLookDegrees() const
{
	return FMath::Abs(PendingLookYaw) + FMath::Abs(PendingLookPitch);
}

void AFactoryPlayerController::SetLookDeltaLogEnabled(bool bEnabled)
{
	bLookDeltaLogEnabled = bEnabled;
	LastLoggedControlRotation = GetControlRotation();
	LookLogStartSeconds = FPlatformTime::Seconds();
	UE_LOG(LogWorldPC, Display, TEXT("[S19][LOOK] delta log %s"), bEnabled ? TEXT("ON") : TEXT("OFF"));
}

void AFactoryPlayerController::ApplyLookSettings()
{
	const FFactorySettingsData& Data = FactorySettings::Get();
	const float NewSpeed =
	    FMath::Clamp(Data.LookSpeed, FactorySettings::LookSpeedMin, FactorySettings::LookSpeedMax);
	const float NewLevel = static_cast<float>(FMath::Clamp(
	    Data.LookSmoothing, FactorySettings::LookSmoothingMin, FactorySettings::LookSmoothingMax));
	const bool bLevelChanged = !FMath::IsNearlyEqual(NewLevel, LookSmoothingLevel);
	const bool bSpeedChanged = !FMath::IsNearlyEqual(NewSpeed, LookSpeedScale);
	const bool bInvertChanged = (Data.InvertY != 0) != bInvertYEnabled;

	LookSpeedScale = NewSpeed;
	LookSmoothingLevel = NewLevel;
	LookSmoothingTimeConstantMs = NewLevel * FactorySettings::LookSmoothingMsPerLevel;
	bInvertYEnabled = Data.InvertY != 0;
	if (bLevelChanged)
	{
		// 切等级时丢掉残余，避免从「平滑」切到「关」时残留一坨旋转。
		ResetPendingLook();
	}

	// 引擎鼠标轴灵敏度永远复位成 0.07°/count 基准（S18 曾把它写成绝对值 1.0 = 14×，
	// 慢速小位移被放大成台阶）。倍率在 AddLookInput 里乘。
	if (PlayerInput != nullptr)
	{
		PlayerInput->SetMouseSensitivity(FactorySettings::EngineMouseAxisSensitivity);
	}

	if (bSpeedChanged || bLevelChanged || bInvertChanged)
	{
		UE_LOG(LogWorldPC, Display,
		       TEXT("[S19][LOOK] settings applied: speed=%.1fx smoothing=%d/10 tau=%.0fms "
		            "invertY=%s engineAxisSens=%.3f (PlayerInput)"),
		       LookSpeedScale, static_cast<int32>(LookSmoothingLevel), LookSmoothingTimeConstantMs,
		       bInvertYEnabled ? TEXT("on") : TEXT("off"),
		       PlayerInput != nullptr ? PlayerInput->GetMouseSensitivityX()
		                              : FactorySettings::EngineMouseAxisSensitivity);
	}
}

void AFactoryPlayerController::LogLookDelta()
{
	const FRotator Now = GetControlRotation();
	const float YawDelta = FRotator::NormalizeAxis(Now.Yaw - LastLoggedControlRotation.Yaw);
	const float PitchDelta = Now.Pitch - LastLoggedControlRotation.Pitch;
	LastLoggedControlRotation = Now;

	const float Dt = LookFrameDeltaSeconds;
	UE_LOG(LogWorldPC, Display,
	       TEXT("[S19][LOOK] frame=%llu fps=%.1f dt=%.1fms speed=%.1fx smooth=%d tau=%.0fms "
	            "rot=(yaw=%.4f pitch=%.4f) applied_yaw=%.4f pending=(yaw=%.4f pitch=%.4f) "
	            "ctrl=(yaw=%.2f pitch=%.2f)"),
	       static_cast<unsigned long long>(GFrameCounter), Dt > 0.0f ? 1.0f / Dt : 0.0f, Dt * 1000.0f,
	       LookSpeedScale, static_cast<int32>(LookSmoothingLevel), LookSmoothingTimeConstantMs, YawDelta,
	       PitchDelta, FrameAppliedLookYaw, PendingLookYaw, PendingLookPitch, Now.Yaw, Now.Pitch);
}

FString AFactoryPlayerController::UIStateToString(EFactoryUIState State)
{
	switch (State)
	{
	case EFactoryUIState::BuildMode:
		return TEXT("BuildMode");
	case EFactoryUIState::Inventory:
		return TEXT("Inventory");
	case EFactoryUIState::Menu:
		return TEXT("Menu");
	case EFactoryUIState::Help:
		return TEXT("Help");
	case EFactoryUIState::Gameplay:
	default:
		return TEXT("Gameplay");
	}
}

FString AFactoryPlayerController::GetUIStateName() const
{
	return UIStateToString(UIState);
}

EFactoryUIState AFactoryPlayerController::ComputeActualUIState() const
{
	// 优先级：帮助 > 菜单 > HUD 面板（背包/科技树/机器面板）> 建造相机 > 游戏。
	// 帮助可以从菜单之上打开（菜单被临时隐藏），所以它必须先判。
	if (IsHelpOpen())
	{
		return EFactoryUIState::Help;
	}
	if (IsMenuOpen())
	{
		return EFactoryUIState::Menu;
	}
	if (HudWidget != nullptr &&
	    (HudWidget->IsInventoryOpen() || HudWidget->IsTechTreeOpen() || HudWidget->IsMachinePanelOpen()))
	{
		return EFactoryUIState::Inventory;
	}
	if (bBuildCameraActive)
	{
		return EFactoryUIState::BuildMode;
	}
	return EFactoryUIState::Gameplay;
}

void AFactoryPlayerController::SetUIState(EFactoryUIState NewState, const TCHAR* Reason)
{
	if (UIState == NewState)
	{
		return;
	}
	const FString From = UIStateToString(UIState);
	const FString To = UIStateToString(NewState);
	UIState = NewState;
	++UIStateTransitionCount;
	LastUIStateTransition = FString::Printf(TEXT("UI: %s->%s"), *From, *To);
	// 验收日志格式固定：`UI: Gameplay->Inventory`（后面附原因/输入模式，方便定位）。
	UE_LOG(LogWorldPC, Display, TEXT("UI: %s->%s reason=%s mode=%s cursor=%d"), *From, *To,
	       Reason != nullptr ? Reason : TEXT("state"),
	       NewState != EFactoryUIState::Gameplay ? TEXT("GameAndUI") : TEXT("GameOnly"),
	       NewState != EFactoryUIState::Gameplay ? 1 : 0);
}

void AFactoryPlayerController::SyncUIState(const TCHAR* Reason)
{
	SetUIState(ComputeActualUIState(), Reason != nullptr ? Reason : TEXT("sync"));
	bInventoryOpen = HudWidget != nullptr && HudWidget->IsInventoryOpen();
}

FString AFactoryPlayerController::GetUIStateSnapshot() const
{
	const bool bInventory = HudWidget != nullptr && HudWidget->IsInventoryOpen();
	const bool bTech = HudWidget != nullptr && HudWidget->IsTechTreeOpen();
	const bool bMachine = HudWidget != nullptr && HudWidget->IsMachinePanelOpen();
	return FString::Printf(
	    TEXT("state=%s mode=%s cursor=%d panels=%d build=%d inventory=%d tech=%d machine=%d menu=%d "
	         "help=%d transitions=%d last=\"%s\""),
	    *GetUIStateName(), *ComputeInputModeName(), bShowMouseCursor ? 1 : 0, CountVisibleUIPanels(),
	    bBuildCameraActive ? 1 : 0, bInventory ? 1 : 0, bTech ? 1 : 0, bMachine ? 1 : 0,
	    IsMenuOpen() ? 1 : 0, IsHelpOpen() ? 1 : 0, UIStateTransitionCount,
	    *LastUIStateTransition);
}

int32 AFactoryPlayerController::CountVisibleUIPanels() const
{
	int32 Panels = 0;
	if (MenuWidget != nullptr && MenuWidget->IsOpen())
	{
		const ESlateVisibility Visibility = MenuWidget->GetVisibility();
		if (Visibility != ESlateVisibility::Collapsed && Visibility != ESlateVisibility::Hidden)
		{
			++Panels;
		}
	}
	if (IsHelpOpen())
	{
		++Panels;
	}
	if (HudWidget != nullptr)
	{
		if (HudWidget->IsInventoryOpen())
		{
			++Panels;
		}
		if (HudWidget->IsTechTreeOpen())
		{
			++Panels;
		}
		if (HudWidget->IsMachinePanelOpen())
		{
			++Panels;
		}
	}
	return Panels;
}

bool AFactoryPlayerController::CloseHudPanels()
{
	if (HudWidget == nullptr)
	{
		return false;
	}
	bool bClosed = false;
	if (HudWidget->IsInventoryOpen())
	{
		HudWidget->SetInventoryOpen(false);
		bClosed = true;
	}
	if (HudWidget->IsTechTreeOpen())
	{
		HudWidget->CloseTechTree();
		bClosed = true;
	}
	if (HudWidget->IsMachinePanelOpen())
	{
		HudWidget->CloseMachinePanel();
		bClosed = true;
	}
	return bClosed;
}

void AFactoryPlayerController::ShowUIHint(const FString& Text)
{
	if (HudWidget != nullptr)
	{
		HudWidget->ShowToast(Text, 2.8f);
	}
	UE_LOG(LogWorldPC, Display, TEXT("UI: hint %s"), *Text);
}

void AFactoryPlayerController::SyncInputMode()
{
	// 先把状态与真实 widget/相机对齐（任何外部路径改了 widget 也会在这里收口）。
	SyncUIState(TEXT("SyncInputMode"));

	const bool bNeedCursor = UIState != EFactoryUIState::Gameplay;
	bShowMouseCursor = bNeedCursor;

	// S18/S30：菜单/面板/建造相机用 GameAndUI（Esc 仍能到 PlayerController，面板能点），
	// 游戏态用 GameOnly + 隐藏光标并重新捕获鼠标；不做 UIOnly（会吃掉 Esc）。
	if (bNeedCursor)
	{
		FInputModeGameAndUI Mode;
		Mode.SetHideCursorDuringCapture(false);
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		SetInputMode(Mode);
	}
	else
	{
		SetInputMode(FInputModeGameOnly());
	}

	if (HudWidget != nullptr)
	{
		// 只有 Gameplay 显示准心；建造相机/面板/菜单/帮助全部隐藏。
		HudWidget->SetCrosshairVisible(UIState == EFactoryUIState::Gameplay);
	}

	const TCHAR* Reason = UIState == EFactoryUIState::Menu
	                          ? TEXT("menu")
	                          : (UIState == EFactoryUIState::Inventory || UIState == EFactoryUIState::Help
	                                 ? TEXT("overlay")
	                                 : (UIState == EFactoryUIState::BuildMode ? TEXT("build_camera")
	                                                                          : TEXT("game")));
	if (bNeedCursor)
	{
		// S19：进菜单/面板/建造相机时丢掉还没应用的旋转，避免关闭 UI 后视角突然跳一下。
		ResetPendingLook();
	}
	const FString Line = FString::Printf(TEXT("mode=%s cursor=%d reason=%s state=%s"),
	                                     bNeedCursor ? TEXT("GameAndUI") : TEXT("GameOnly"),
	                                     bShowMouseCursor ? 1 : 0, Reason, *GetUIStateName());
	if (Line != LastInputModeLine)
	{
		LastInputModeLine = Line;
		UE_LOG(LogWorldPC, Display, TEXT("[S18][INPUT] %s"), *Line);
	}
}

FString AFactoryPlayerController::ComputeInputModeName() const
{
	return UIState != EFactoryUIState::Gameplay ? TEXT("GameAndUI") : TEXT("GameOnly");
}

void AFactoryPlayerController::UpdateInputModeIfNeeded()
{
	// S30：每帧检查真实状态。输入模式位同时纳入，防止只改光标/面板布尔值的路径漏同步。
	const EFactoryUIState Actual = ComputeActualUIState();
	const int32 StateBits = (Actual == EFactoryUIState::Menu ? 1 : 0) |
	                        (Actual == EFactoryUIState::Inventory || Actual == EFactoryUIState::Help ? 2 : 0) |
	                        (Actual == EFactoryUIState::BuildMode ? 4 : 0) |
	                        (Actual == EFactoryUIState::Gameplay ? 8 : 0);
	if (Actual == UIState && StateBits == LastInputState)
	{
		return;
	}
	LastInputState = StateBits;
	SyncInputMode();
}

void AFactoryPlayerController::LogInputSetup()
{
	UInputSettings* Settings = const_cast<UInputSettings*>(UInputSettings::GetInputSettings());
	auto KeyList = [](const auto& Mappings) -> FString
	{
		FString Text;
		for (const auto& Mapping : Mappings)
		{
			if (!Text.IsEmpty())
			{
				Text += TEXT(",");
			}
			Text += Mapping.Key.GetFName().ToString();
		}
		return Text.IsEmpty() ? TEXT("-") : Text;
	};

	TArray<FInputAxisKeyMapping> MoveForward;
	TArray<FInputAxisKeyMapping> MoveRight;
	TArray<FInputAxisKeyMapping> Turn;
	TArray<FInputAxisKeyMapping> LookUp;
	TArray<FInputActionKeyMapping> Jump;
	if (Settings != nullptr)
	{
		Settings->GetAxisMappingByName(FName("MoveForward"), MoveForward);
		Settings->GetAxisMappingByName(FName("MoveRight"), MoveRight);
		Settings->GetAxisMappingByName(FName("Turn"), Turn);
		Settings->GetAxisMappingByName(FName("LookUp"), LookUp);
		Settings->GetActionMappingByName(FName("Jump"), Jump);
	}

	UE_LOG(LogWorldPC, Display,
	       TEXT("[S18][INPUT] axis MoveForward=%d(%s) MoveRight=%d(%s) Turn=%d(%s) "
	            "LookUp=%d(%s) jumpAction=%d(%s)"),
	       MoveForward.Num(), *KeyList(MoveForward), MoveRight.Num(), *KeyList(MoveRight),
	       Turn.Num(), *KeyList(Turn), LookUp.Num(), *KeyList(LookUp), Jump.Num(), *KeyList(Jump));

	const TCHAR* CaptureMode = Settings != nullptr
	                               ? (Settings->DefaultViewportMouseCaptureMode ==
	                                          EMouseCaptureMode::CapturePermanently_IncludingInitialMouseDown
	                                      ? TEXT("CapturePermanently_IncludingInitialMouseDown")
	                                      : TEXT("other"))
	                               : TEXT("unknown");
	UE_LOG(LogWorldPC, Display,
	       TEXT("[S18][INPUT] classes: playerInput=%s inputComponent=%s smoothing=%d capture=%s "
	            "sens=%d%% mode=%s cursor=%d pawn=%s"),
	       PlayerInput != nullptr ? *PlayerInput->GetClass()->GetName() : TEXT("none"),
	       InputComponent != nullptr ? *InputComponent->GetClass()->GetName() : TEXT("none"),
	       Settings != nullptr && Settings->bEnableMouseSmoothing ? 1 : 0, CaptureMode,
	       FactorySettings::Get().MouseSensitivity, *ComputeInputModeName(), bShowMouseCursor ? 1 : 0,
	       GetPawn() != nullptr ? *GetPawn()->GetName() : TEXT("none"));

	if (MoveForward.Num() == 0 || MoveRight.Num() == 0 || Turn.Num() == 0 || LookUp.Num() == 0 ||
	    Jump.Num() == 0)
	{
		UE_LOG(LogWorldPC, Error,
		       TEXT("[S18][INPUT] MISSING input mappings - check Config/DefaultInput.ini "
		            "(WASD/mouse/jump will not work)"));
	}
}

AFactoryGhostPreview* AFactoryPlayerController::EnsureGhostPreview()
{
	if (GhostPreview != nullptr)
	{
		return GhostPreview;
	}
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	GhostPreview = World->SpawnActor<AFactoryGhostPreview>(AFactoryGhostPreview::StaticClass(),
	                                                       FTransform::Identity, Params);
	return GhostPreview;
}

bool AFactoryPlayerController::GetMouseTile(int32& OutX, int32& OutY) const
{
	if (!IsLocalController())
	{
		return false;
	}
	FVector WorldOrigin;
	FVector WorldDirection;
	if (!DeprojectMousePositionToWorld(WorldOrigin, WorldDirection))
	{
		return false;
	}
	if (FMath::Abs(WorldDirection.Z) < 1.0e-4f)
	{
		return false;
	}

	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();

	FVector Focus = GetPawn() != nullptr ? GetPawn()->GetActorLocation() : FVector::ZeroVector;
	// S14：V 建造相机已改成挂在角色上的 SpringArm；地面平面仍以角色 XY 为锚点。
	float PlaneZ = static_cast<float>(
	    Runtime.GroundHeightCm(FMath::FloorToInt(Focus.X / BuildTileSizeCm), FMath::FloorToInt(Focus.Y / BuildTileSizeCm)));

	int32 TileX = 0;
	int32 TileY = 0;
	for (int32 Iteration = 0; Iteration < 3; ++Iteration)
	{
		const float T = (PlaneZ - WorldOrigin.Z) / WorldDirection.Z;
		if (T <= 0.0f)
		{
			return false;
		}
		const FVector Hit = WorldOrigin + WorldDirection * T;
		TileX = FMath::FloorToInt(Hit.X / BuildTileSizeCm);
		TileY = FMath::FloorToInt(Hit.Y / BuildTileSizeCm);
		const float NewZ = static_cast<float>(Runtime.GroundHeightCm(TileX, TileY));
		if (FMath::Abs(NewZ - PlaneZ) < 1.0f)
		{
			break;
		}
		PlaneZ = NewZ;
	}
	OutX = TileX;
	OutY = TileY;
	return true;
}

void AFactoryPlayerController::UpdateGhostForTile(int32 X, int32 Y)
{
	if (GhostPreview == nullptr)
	{
		EnsureGhostPreview();
	}
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || GhostPreview == nullptr)
	{
		return;
	}
	World::Game::FBuildSystem* Builder = Sim->GetBuildSystem();
	if (Builder == nullptr)
	{
		return;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();

	LastGhostX = X;
	LastGhostY = Y;
	bHasGhostTile = true;

	if (bDemolishMode)
	{
		Builder->SetGhostVisible(false);
		int32 StartX = X;
		int32 StartY = Y;
		int32 Width = 1;
		int32 Height = 1;
		if (bLeftMouseDown)
		{
			StartX = FMath::Min(DemolishStartX, X);
			StartY = FMath::Min(DemolishStartY, Y);
			Width = FMath::Abs(X - DemolishStartX) + 1;
			Height = FMath::Abs(Y - DemolishStartY) + 1;
		}
		GhostPreview->ShowDemolishCursor(StartX, StartY, Width, Height, &Runtime);
		return;
	}

	const World::Game::FGhostState Ghost = Builder->UpdateGhost(X, Y);
	GhostPreview->ApplyGhost(Ghost, &Runtime);
}

void AFactoryPlayerController::SelectBuildIndex(int32 Index)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return;
	}
	World::Game::FBuildSystem* Builder = Sim->GetBuildSystem();

	// 快捷栏里有可建造物品时优先选它（背包 ↔ 建造打通）。
	// S25：只有数字键 1..0 的 0..9 才查快捷栏；world.select 的建造栏下标（如 20）不受影响。
	std::uint16_t BuildDefId = World::Data::InvalidId;
	const World::Game::FInventory& Inventory = Sim->GetInventory();
	if (Index >= 0 && Index < World::Game::InventoryHotbarSlots && Inventory.IsValidSlot(Index))
	{
		const World::Game::FInvSlot& Slot = Inventory.GetSlot(Index);
		if (!Slot.IsEmpty() && World::Game::FBuildSystem::IsBuildableItem(Slot.ItemId, &BuildDefId))
		{
			Builder->SelectBuildingItem(Slot.ItemId);
		}
		else
		{
			Builder->SelectIndex(Index);
		}
	}
	else
	{
		Builder->SelectIndex(Index);
	}

	if (HudWidget != nullptr && HudWidget->GetInventoryPanel() != nullptr)
	{
		HudWidget->GetInventoryPanel()->SetSelectedHotbar(Index);
	}
	if (bHasGhostTile)
	{
		UpdateGhostForTile(LastGhostX, LastGhostY);
	}
	const World::Game::FBuildDef* Def = Builder->GetSelectedDef();
	UE_LOG(LogWorldPC, Display, TEXT("[S7] selected build %d: %s"), Index,
	       Def != nullptr ? UTF8_TO_TCHAR(Def->Key) : TEXT("none"));
}

void AFactoryPlayerController::RotateBuild()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim != nullptr && Sim->GetBuildSystem() != nullptr)
	{
		Sim->GetBuildSystem()->Rotate();
		if (bHasGhostTile)
		{
			UpdateGhostForTile(LastGhostX, LastGhostY);
		}
	}
}

void AFactoryPlayerController::ToggleDemolishMode()
{
	bDemolishMode = !bDemolishMode;
	bLeftMouseDown = false;
	if (GhostPreview != nullptr)
	{
		GhostPreview->HideGhost();
	}
	UE_LOG(LogWorldPC, Display, TEXT("[S7] demolish mode %s"), bDemolishMode ? TEXT("ON") : TEXT("OFF"));
}

bool AFactoryPlayerController::ToggleInventory()
{
	if (HudWidget == nullptr)
	{
		return false;
	}
	// S30：菜单是最高优先级的常驻面板；Tab 在菜单里不穿透，明确提示。
	if (IsMenuOpen())
	{
		ShowUIHint(TEXT("菜单打开时不能切换背包（先按 Esc 关闭菜单）"));
		UE_LOG(LogWorldPC, Display, TEXT("UI: Tab ignored (menu open, state=%s)"), *GetUIStateName());
		return false;
	}
	if (IsHelpOpen())
	{
		CloseHelp();
		if (IsMenuOpen())
		{
			return false;
		}
	}
	if (HudWidget->IsInventoryOpen())
	{
		HudWidget->SetInventoryOpen(false);
		SyncUIState(TEXT("Tab close inventory"));
		SyncInputMode();
		UE_LOG(LogWorldPC, Display, TEXT("[S25] inventory closed state=%s"), *GetUIStateName());
		return false;
	}

	// S30：建造中按 Tab = 先退出建造，再开背包（不保留幽灵/拆除子状态），只打一次迁移。
	const bool bWasBuildMode = bBuildCameraActive;
	if (bWasBuildMode)
	{
		LeaveBuildCameraInternal();
	}
	CloseHudPanels();
	HudWidget->SetInventoryOpen(true);
	SyncUIState(TEXT("Tab open inventory"));
	SyncInputMode();
	if (bWasBuildMode)
	{
		ShowUIHint(TEXT("已退出建造视角，打开背包"));
	}
	UE_LOG(LogWorldPC, Display, TEXT("[S25] inventory opened state=%s"), *GetUIStateName());
	return true;
}

bool AFactoryPlayerController::IsInventoryOpen() const
{
	return HudWidget != nullptr && HudWidget->IsInventoryOpen();
}

bool AFactoryPlayerController::ToggleTechTree()
{
	if (HudWidget == nullptr)
	{
		return false;
	}
	if (IsMenuOpen())
	{
		ShowUIHint(TEXT("菜单打开时不能打开科技树"));
		return false;
	}
	if (IsHelpOpen())
	{
		CloseHelp();
		if (IsMenuOpen())
		{
			return false;
		}
	}
	if (HudWidget->IsTechTreeOpen())
	{
		HudWidget->CloseTechTree();
		SyncUIState(TEXT("N close tech tree"));
		SyncInputMode();
		UE_LOG(LogWorldPC, Display, TEXT("[S10.2] N tech tree: closed"));
		return false;
	}

	// S30：科技树与背包/机器面板互斥；建造相机先退出，保证同一时刻只有一个 UI 状态。
	if (bBuildCameraActive)
	{
		LeaveBuildCameraInternal();
	}
	CloseHudPanels();
	HudWidget->OpenTechTree();
	SyncUIState(TEXT("N open tech tree"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S10.2] N tech tree: open state=%s"), *GetUIStateName());
	return true;
}

bool AFactoryPlayerController::IsTechTreeOpen() const
{
	return HudWidget != nullptr && HudWidget->IsTechTreeOpen();
}

bool AFactoryPlayerController::ToggleMachinePanel()
{
	if (HudWidget == nullptr)
	{
		return false;
	}
	if (IsMenuOpen())
	{
		ShowUIHint(TEXT("菜单打开时不能打开机器面板"));
		return false;
	}
	if (IsHelpOpen())
	{
		CloseHelp();
		if (IsMenuOpen())
		{
			return false;
		}
	}
	if (HudWidget->IsMachinePanelOpen())
	{
		CloseMachinePanel();
		return false;
	}
	int32 X = 0;
	int32 Y = 0;
	if (!FindMachineTarget(X, Y))
	{
		HudWidget->ShowToast(TEXT("机器面板：把鼠标移到机器上，或走近机器（8 格内）"), 3.5f);
		return false;
	}
	return OpenMachinePanelAt(X, Y);
}

bool AFactoryPlayerController::OpenMachinePanelAt(int32 X, int32 Y)
{
	if (HudWidget == nullptr)
	{
		return false;
	}
	if (IsMenuOpen())
	{
		ShowUIHint(TEXT("菜单打开时不能打开机器面板"));
		return false;
	}
	FString RangeReason;
	if (!IsWithinInteractionRange(X, Y, &RangeReason))
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S14] machine panel rejected at (%d,%d): %s"), X, Y,
		       *RangeReason);
		HudWidget->ShowToast(FString::Printf(TEXT("机器交互：%s"), *RangeReason), 3.0f);
		return false;
	}
	// S30：机器面板是一个 HUD 面板态（Inventory）；建造中点击机器时先退出建造相机。
	if (IsHelpOpen())
	{
		CloseHelp();
		if (IsMenuOpen())
		{
			return false;
		}
	}
	if (bBuildCameraActive)
	{
		LeaveBuildCameraInternal();
	}
	CloseHudPanels();
	const bool bOpen = HudWidget->OpenMachinePanelForTile(X, Y);
	if (bOpen)
	{
		SyncUIState(TEXT("open machine panel"));
		SyncInputMode();
		UE_LOG(LogWorldPC, Display, TEXT("[S10.2] machine panel open at (%d,%d) state=%s"), X, Y,
		       *GetUIStateName());
	}
	return bOpen;
}

void AFactoryPlayerController::CloseMachinePanel()
{
	if (HudWidget != nullptr)
	{
		HudWidget->CloseMachinePanel();
	}
	SyncUIState(TEXT("close machine panel"));
	SyncInputMode();
}

bool AFactoryPlayerController::IsMachinePanelOpen() const
{
	return HudWidget != nullptr && HudWidget->IsMachinePanelOpen();
}

bool AFactoryPlayerController::FindMachineTarget(int32& OutX, int32& OutY) const
{
	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();

	if (bBuildCameraActive)
	{
		int32 MouseX = 0;
		int32 MouseY = 0;
		if (GetMouseTile(MouseX, MouseY))
		{
			const World::Sim::Machine* UnderMouse = World.FindMachineAt(MouseX, MouseY);
			if (UnderMouse != nullptr)
			{
				FString RangeReason;
				if (IsWithinInteractionRange(UnderMouse->X, UnderMouse->Y, &RangeReason))
				{
					OutX = UnderMouse->X;
					OutY = UnderMouse->Y;
					return true;
				}
				UE_LOG(LogWorldPC, Display, TEXT("[S14] machine under cursor too far: (%d,%d) %s"),
				       UnderMouse->X, UnderMouse->Y, *RangeReason);
				return false;
			}
		}
	}

	const APawn* MyPawn = GetPawn();
	if (MyPawn == nullptr)
	{
		return false;
	}
	const FVector PlayerLocation = MyPawn->GetActorLocation();
	const World::Sim::Machine* Best = nullptr;
	double BestDistanceCm = static_cast<double>(InteractionRangeCm) + 0.5;
	for (const World::Sim::Machine& Machine : World.Machines())
	{
		if (!Machine.bAlive)
		{
			continue;
		}
		// 机器占地中心在碰撞/面板里都按格子中心算；交互距离 ≤8 m。
		const double CenterX =
		    (static_cast<double>(Machine.X) + Machine.EffectiveWidth() * 0.5) * BuildTileSizeCm;
		const double CenterY =
		    (static_cast<double>(Machine.Y) + Machine.EffectiveHeight() * 0.5) * BuildTileSizeCm;
		const double DistanceCm =
		    FVector2D(PlayerLocation.X - CenterX, PlayerLocation.Y - CenterY).Size();
		if (DistanceCm < BestDistanceCm)
		{
			BestDistanceCm = DistanceCm;
			Best = &Machine;
		}
	}
	if (Best == nullptr)
	{
		return false;
	}
	OutX = Best->X;
	OutY = Best->Y;
	return true;
}

void AFactoryPlayerController::OnLeftMousePressed()
{
	// S18：菜单/面板打开时点击只走 UI，不穿透到世界（GameAndUI 下也必须显式挡住）。
	if (IsMenuOpen() || (HudWidget != nullptr && HudWidget->IsAnyOverlayOpen()))
	{
		return;
	}
	if (!bBuildCameraActive)
	{
		// 第一人称/第三人称：左键 = 对当前准心目标交互（机器面板 / 矿脉 / POI）。
		RefreshInteractionTarget();
		TryInteractWithTarget();
		return;
	}
	int32 X = 0;
	int32 Y = 0;
	if (!GetMouseTile(X, Y))
	{
		return;
	}
	bLeftMouseDown = true;
	DemolishStartX = X;
	DemolishStartY = Y;

	if (!bDemolishMode)
	{
		// S10.2：点已有机器 = 打开机器面板（原来这里只会得到 TILE OCCUPIED）。
		const USimSubsystem* Sim = USimSubsystem::Get(this);
		const World::Sim::Machine* Machine =
		    Sim != nullptr && Sim->IsRuntimeReady()
		        ? Sim->GetRuntime().GetWorld().FindMachineAt(X, Y)
		        : nullptr;
		if (Machine != nullptr)
		{
			OpenMachinePanelAt(X, Y);
			return;
		}
		BuildAtTile(X, Y);
	}
	else
	{
		UpdateGhostForTile(X, Y);
	}
}

void AFactoryPlayerController::OnLeftMouseReleased()
{
	if (!bLeftMouseDown)
	{
		return;
	}
	bLeftMouseDown = false;
	if (!bDemolishMode || !bBuildCameraActive)
	{
		return;
	}
	int32 X = 0;
	int32 Y = 0;
	if (!GetMouseTile(X, Y))
	{
		return;
	}
	DemolishRect(DemolishStartX, DemolishStartY, X, Y);
	UpdateGhostForTile(X, Y);
}

bool AFactoryPlayerController::IsWithinInteractionRange(int32 TileX, int32 TileY,
                                                        FString* OutReason) const
{
	const APawn* MyPawn = GetPawn();
	if (MyPawn == nullptr)
	{
		if (OutReason != nullptr)
		{
			*OutReason = TEXT("没有玩家 Pawn");
		}
		return false;
	}
	const FVector Location = MyPawn->GetActorLocation();
	const double CenterX = static_cast<double>(TileX) * BuildTileSizeCm + BuildTileSizeCm * 0.5;
	const double CenterY = static_cast<double>(TileY) * BuildTileSizeCm + BuildTileSizeCm * 0.5;
	const double DistanceCm =
	    FVector2D(Location.X - CenterX, Location.Y - CenterY).Size();
	if (DistanceCm <= static_cast<double>(InteractionRangeCm) + 0.5)
	{
		return true;
	}
	if (OutReason != nullptr)
	{
		*OutReason = FString::Printf(TEXT("距离 %.1f m 超过 %.0f m 交互上限"), DistanceCm / 100.0,
		                            InteractionRangeCm / 100.0f);
	}
	return false;
}

bool AFactoryPlayerController::BuildAtTile(int32 X, int32 Y)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return false;
	}
	// S14：建造 ≤8 m（game/16 §5）。
	FString RangeReason;
	if (!IsWithinInteractionRange(X, Y, &RangeReason))
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S14] build rejected at (%d,%d): %s"), X, Y, *RangeReason);
		FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Error); // S31: build rejected
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(FString::Printf(TEXT("建造失败：%s"), *RangeReason), 3.0f);
		}
		return false;
	}
	const World::Game::FBuildOutcome Outcome = Sim->GetBuildSystem()->BuildAt(X, Y);
	if (Outcome.bOk)
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S7] build %s at (%d,%d) entity=%d"),
		       UTF8_TO_TCHAR(Sim->GetBuildSystem()->GetLastActionText().c_str()), X, Y,
		       Outcome.EntityId);
		// C2：真正落成后压平足迹、摧毁范围内草/树/石头，只重建受影响的地形区块。
		const FactoryC2::FPlacementFlattenResult TerrainResult =
		    FactoryC2::HandleBuildOutcome(GetWorld(), Sim, Outcome);
		UE_LOG(LogWorldPC, Display, TEXT("[C2] placement terrain: %s"), *TerrainResult.Describe());
		FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Build); // S31: built
	}
	else
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S7] build rejected at (%d,%d): %s"), X, Y,
		       UTF8_TO_TCHAR(Outcome.Error.c_str()));
		FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Error); // S31: build failed
	}
	UpdateGhostForTile(X, Y);
	return Outcome.bOk;
}

bool AFactoryPlayerController::DemolishAtTile(int32 X, int32 Y)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return false;
	}
	FString RangeReason;
	if (!IsWithinInteractionRange(X, Y, &RangeReason))
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S14] demolish rejected at (%d,%d): %s"), X, Y, *RangeReason);
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(FString::Printf(TEXT("拆除失败：%s"), *RangeReason), 3.0f);
		}
		return false;
	}
	const World::Game::FBuildOutcome Outcome = Sim->GetBuildSystem()->DemolishAt(X, Y);
	UE_LOG(LogWorldPC, Display, TEXT("[S7] demolish (%d,%d): %s"), X, Y,
	       Outcome.bOk ? UTF8_TO_TCHAR(Sim->GetBuildSystem()->GetLastActionText().c_str())
	                   : UTF8_TO_TCHAR(Outcome.Error.c_str()));
	return Outcome.bOk;
}

bool AFactoryPlayerController::DemolishRect(int32 X0, int32 Y0, int32 X1, int32 Y1)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return false;
	}
	for (int32 Y = FMath::Min(Y0, Y1); Y <= FMath::Max(Y0, Y1); ++Y)
	{
		for (int32 X = FMath::Min(X0, X1); X <= FMath::Max(X0, X1); ++X)
		{
			FString RangeReason;
			if (!IsWithinInteractionRange(X, Y, &RangeReason))
			{
				UE_LOG(LogWorldPC, Display,
				       TEXT("[S14] demolish rect rejected at (%d,%d): %s"), X, Y, *RangeReason);
				if (HudWidget != nullptr)
				{
					HudWidget->ShowToast(FString::Printf(TEXT("框选拆除失败：%s"), *RangeReason), 3.0f);
				}
				return false;
			}
		}
	}
	const World::Game::FDemolishReport Report = Sim->GetBuildSystem()->DemolishRect(X0, Y0, X1, Y1);
	UE_LOG(LogWorldPC, Display, TEXT("[S7] %s"),
	       UTF8_TO_TCHAR(Sim->GetBuildSystem()->GetLastActionText().c_str()));
	return Report.bOk;
}

void AFactoryPlayerController::OnToggleInventoryKey()
{
	ToggleInventory();
}

void AFactoryPlayerController::OnToggleTechTreeKey()
{
	if (IsMenuOpen())
	{
		return;
	}
	ToggleTechTree();
}

void AFactoryPlayerController::OnMachinePanelKey()
{
	if (IsMenuOpen())
	{
		return;
	}
	ToggleMachinePanel();
}

void AFactoryPlayerController::OnInteractPressed()
{
	if (IsInventoryOpen() || IsMenuOpen())
	{
		return;
	}
	// S18：第一/第三人称下右键 = 准心目标交互（机器面板 / 矿脉 / POI / 掉落物）。
	if (!bBuildCameraActive)
	{
		RefreshInteractionTarget();
		if (TryInteractWithTarget())
		{
			return;
		}
	}
	// S16：右键先尝试搜刮玩家 6 m 内的 POI（第一人称和建造相机都能用，因为 POI 不是机器）。
	if (APawn* MyPawn = GetPawn())
	{
		if (UWorld* OwnerWorld = GetWorld())
		{
			for (TActorIterator<AFactoryWorldView> It(OwnerWorld); It; ++It)
			{
				FString Toast;
				FString LogLine;
				std::uint16_t ItemId = World::Data::InvalidId;
				std::int32_t ItemCount = 0;
				if (It->TryLootNearestPoi(MyPawn->GetActorLocation(), Toast, ItemId, ItemCount, LogLine))
				{
					return;
				}
			}
		}
	}

	if (!bBuildCameraActive)
	{
		return;
	}
	int32 X = 0;
	int32 Y = 0;
	if (!GetMouseTile(X, Y))
	{
		return;
	}
	FeedMachineAt(X, Y);
}

void AFactoryPlayerController::OnDropItemKey()
{
	// Minecraft Q：丢弃当前选中快捷栏格里的 1 件物品，在脚下形成可拾回的地面掉落物。
	// 背包/菜单打开时不丢（避免误操作与 UI 光标堆语义冲突）。
	if (IsInventoryOpen() || IsMenuOpen() || IsHelpOpen())
	{
		return;
	}
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	World::Game::FInventory& Inventory = Sim->GetRuntime().GetInventory();
	const int32 HotbarSlot = (HudWidget != nullptr && HudWidget->GetInventoryPanel() != nullptr)
	                             ? HudWidget->GetInventoryPanel()->GetSelectedHotbar()
	                             : 0;
	const World::Game::FInvSlot& Slot = Inventory.GetSlot(HotbarSlot);
	if (Slot.IsEmpty())
	{
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(TEXT("快捷栏该格是空的，没有可丢弃的物品"), 2.5f);
		}
		return;
	}
	const std::uint16_t ItemId = Slot.ItemId;
	const std::uint16_t CountBefore = Slot.Count;
	if (Inventory.RemoveItem(ItemId, 1) <= 0)
	{
		return;
	}
	// 掉在玩家脚下（按 Pawn 世界坐标取地块）。
	int32 DropTileX = 0;
	int32 DropTileY = 0;
	if (const APawn* MyPawn = GetPawn())
	{
		DropTileX = FMath::FloorToInt(MyPawn->GetActorLocation().X / BuildTileSizeCm);
		DropTileY = FMath::FloorToInt(MyPawn->GetActorLocation().Y / BuildTileSizeCm);
	}
	const World::Sim::EntityId Dropped =
	    Sim->GetRuntime().GetWorld().DropItem(DropTileX, DropTileY, ItemId, 1);
	if (Dropped == World::Sim::InvalidEntityId)
	{
		// 掉落失败（上限/无效）：把物品还回背包。
		Inventory.AddItem(ItemId, 1);
		return;
	}
	const FString Toast = FString::Printf(TEXT("丢弃 %s ×1（对着地面点右键可拾回）"),
	                                      *FactoryUI::ItemName(ItemId));
	if (HudWidget != nullptr)
	{
		HudWidget->ShowToast(Toast, 3.0f);
		HudWidget->RefreshFromSimulation();
	}
	UE_LOG(LogWorldPC, Display, TEXT("[S18][INTERACT] dropped item %u x1 at (%d,%d), was x%u"),
	       static_cast<unsigned>(ItemId), DropTileX, DropTileY, static_cast<unsigned>(CountBefore));
}

bool AFactoryPlayerController::FeedMachineAt(int32 X, int32 Y)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return false;
	}
	FString RangeReason;
	if (!IsWithinInteractionRange(X, Y, &RangeReason))
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S14] feed rejected at (%d,%d): %s"), X, Y, *RangeReason);
		if (HudWidget != nullptr)
		{
			HudWidget->ShowToast(FString::Printf(TEXT("机器交互：%s"), *RangeReason), 3.0f);
		}
		return false;
	}
	const World::Game::FInventory& Inventory = Sim->GetInventory();
	int32 HotbarSlot = 0;
	if (HudWidget != nullptr && HudWidget->GetInventoryPanel() != nullptr)
	{
		HotbarSlot = HudWidget->GetInventoryPanel()->GetSelectedHotbar();
	}
	if (!Inventory.IsValidSlot(HotbarSlot))
	{
		return false;
	}
	const World::Game::FInvSlot& Slot = Inventory.GetSlot(HotbarSlot);
	if (Slot.IsEmpty())
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S7] E feed: hotbar slot %d is empty"), HotbarSlot + 1);
		return false;
	}

	std::string Error;
	const int32_t Moved = Sim->GetBuildSystem()->FeedFromInventory(
	    X, Y, Slot.ItemId, static_cast<int32_t>(Slot.Count), &Error);
	Sim->GetRuntime().SyncPlayerFromInventory();
	if (Moved > 0)
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S7] E feed: sent %d x item %u to (%d,%d)"), Moved,
		       static_cast<unsigned>(Slot.ItemId), X, Y);
	}
	else
	{
		UE_LOG(LogWorldPC, Display, TEXT("[S7] E feed rejected at (%d,%d): %s"), X, Y,
		       UTF8_TO_TCHAR(Error.c_str()));
	}
	return Moved > 0;
}

void AFactoryPlayerController::CreateHelpWidget()
{
	if (HelpWidget != nullptr || !IsLocalController())
	{
		return;
	}
	if (!FSlateApplication::IsInitialized())
	{
		UE_LOG(LogWorldPC, Warning, TEXT("[S27] help skipped: Slate is not initialized (headless?)"));
		return;
	}
	HelpWidget = CreateWidget<UFactoryHelpWidget>(this, UFactoryHelpWidget::StaticClass());
	if (HelpWidget != nullptr)
	{
		// 高于暂停菜单(10)：H 可以在暂停菜单上打开，Esc/H/点击关闭后回到菜单。
		HelpWidget->AddToViewport(20);
		HelpWidget->SetOpen(false);
		UE_LOG(LogWorldPC, Display, TEXT("[S27] help widget created (ZOrder=20, %s)"),
		       *HelpWidget->GetLayoutLine());
	}
	else
	{
		UE_LOG(LogWorldPC, Error, TEXT("[S27] failed to create help widget"));
	}
}

bool AFactoryPlayerController::IsHelpOpen() const
{
	return HelpWidget != nullptr && HelpWidget->IsOpen();
}

void AFactoryPlayerController::ToggleHelp()
{
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		if (Flow->GetState() == EFactoryGameState::Loading)
		{
			return;
		}
	}
	if (IsHelpOpen())
	{
		CloseHelp();
		return;
	}
	CreateHelpWidget();
	if (HelpWidget == nullptr)
	{
		return;
	}

	// S30：帮助是独立状态。从菜单打开时先隐藏菜单（游戏仍暂停），关闭帮助后回到菜单；
	// 从背包/建造打开时先收起它们，关闭帮助回 Gameplay。同一时刻只有一个可见面板。
	UIStateBeforeHelp = IsMenuOpen() ? EFactoryUIState::Menu : EFactoryUIState::Gameplay;
	if (IsMenuOpen())
	{
		bMenuSuspendedForHelp = true;
		if (MenuWidget != nullptr)
		{
			MenuWidget->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	if (bBuildCameraActive)
	{
		LeaveBuildCameraInternal();
	}
	CloseHudPanels();
	HelpWidget->SetOpen(true);
	SyncUIState(TEXT("H help open"));
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S27] H help %s: %s state=%s (before=%s)"),
	       IsHelpOpen() ? TEXT("open") : TEXT("closed"), *HelpWidget->GetLayoutLine(), *GetUIStateName(),
	       *UIStateToString(UIStateBeforeHelp));
}

void AFactoryPlayerController::CloseHelp()
{
	if (HelpWidget == nullptr || !HelpWidget->IsOpen())
	{
		return;
	}
	HelpWidget->SetOpen(false);
	if (bMenuSuspendedForHelp && MenuWidget != nullptr && MenuWidget->IsOpen())
	{
		bMenuSuspendedForHelp = false;
		MenuWidget->SetVisibility(ESlateVisibility::Visible);
		SyncUIState(TEXT("H/Esc help close -> menu"));
	}
	else
	{
		bMenuSuspendedForHelp = false;
		SyncUIState(TEXT("H/Esc help close"));
	}
	SyncInputMode();
	UE_LOG(LogWorldPC, Display, TEXT("[S27] H help closed state=%s"), *GetUIStateName());
}

UFactoryHelpWidget* AFactoryPlayerController::EnsureHelpForSelfCheck()
{
	if (HelpWidget != nullptr)
	{
		return HelpWidget;
	}
	// 与 EnsureHudForSelfCheck 同理：无 Slate 时用 World 当 Outer 建 widget，只做布局证据。
	if (UWorld* World = GetWorld())
	{
		HelpWidget = CreateWidget<UFactoryHelpWidget>(World, UFactoryHelpWidget::StaticClass());
	}
	if (HelpWidget == nullptr)
	{
		HelpWidget = CreateWidget<UFactoryHelpWidget>(this, UFactoryHelpWidget::StaticClass());
	}
	if (HelpWidget != nullptr)
	{
		HelpWidget->EnsureLayout();
		HelpWidget->SetOpen(false);
		UE_LOG(LogWorldPC, Display, TEXT("[S21] headless help widget created for self check (%s)"),
		       *HelpWidget->GetLayoutLine());
	}
	return HelpWidget;
}

void AFactoryPlayerController::ToggleGoalFold()
{
	if (HudWidget != nullptr)
	{
		HudWidget->ToggleGoalFold();
	}
}

void AFactoryPlayerController::OnHelpKey()
{
	ToggleHelp();
}

void AFactoryPlayerController::OnGoalFoldKey()
{
	ToggleGoalFold();
}

void AFactoryPlayerController::OnEscapePressed()
{
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		if (Flow->GetState() == EFactoryGameState::GameOver)
		{
			// 读档失败/等待读档时，Esc 回主菜单，避免软锁。
			Flow->RequestMainMenu(TEXT("esc from gameover"));
			UE_LOG(LogWorldPC, Display, TEXT("[S14] ESC: GameOver -> MainMenu"));
			return;
		}
		if (Flow->GetState() == EFactoryGameState::Loading)
		{
			return;
		}
	}
	// S27/S30：H 帮助在最上层（可盖暂停菜单），Esc 先关它；若是从菜单打开的，回到菜单。
	if (IsHelpOpen())
	{
		CloseHelp();
		return;
	}
	if (HandleMenuEscape())
	{
		return;
	}
	// S30：HUD 面板（机器/科技树/背包）Esc = 关闭并回 Gameplay，一次迁移。
	if (IsMachinePanelOpen())
	{
		CloseMachinePanel();
		return;
	}
	if (IsTechTreeOpen())
	{
		if (HudWidget != nullptr)
		{
			HudWidget->CloseTechTree();
		}
		SyncUIState(TEXT("Esc close tech tree"));
		SyncInputMode();
		return;
	}
	if (IsInventoryOpen())
	{
		ToggleInventory();
		return;
	}
	// 建造模式：拆除子模式先退拆除，再按一次退出建造（回到 Gameplay）。
	if (bDemolishMode)
	{
		ToggleDemolishMode();
		return;
	}
	if (bBuildCameraActive)
	{
		LeaveBuildCamera();
		return;
	}
	// S14：没有其它面板/相机时，Esc 走统一状态机 → Paused（SetGamePaused，模拟冻结 UI 不冻）。
	PauseGame();
}

void AFactoryPlayerController::PauseGame()
{
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		Flow->RequestPause(TEXT("player pause"));
		return;
	}
	OpenPauseMenu();
}

void AFactoryPlayerController::ResumeGame()
{
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		Flow->RequestResume(TEXT("player resume"));
		return;
	}
	CloseMenu();
}

void AFactoryPlayerController::StartGameSession(EFactorySessionKind Kind, int32 Seed)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		Flow->StartSession(Kind, TEXT("player start session"), Seed);
		return;
	}
	// 防御性回退（没有状态机子系统的世界/纯测试）：保持 S13 行为。
	if (Sim == nullptr)
	{
		return;
	}
	CloseMenu();
	if (Kind == EFactorySessionKind::NewGame)
	{
		// 清单第 2 项：新游戏走干净开局，不自动摆放建筑。
		// S44：Seed>0 用开始界面上显示的种子。
		Sim->StartNewWorld(Seed);
		Sim->StartPlaySession();
	}
}

bool AFactoryPlayerController::LoadSaveSlotFromUI(const FString& SlotId, FString& OutMessage)
{
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		return Flow->RequestLoadSlot(SlotId, TEXT("menu load"), &OutMessage);
	}
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr)
	{
		OutMessage = TEXT("读取失败：模拟子系统不可用");
		return false;
	}
	const bool bOk = Sim->LoadGameFromSlot(SlotId);
	OutMessage = bOk ? FString::Printf(TEXT("已读取 %s"), *FactorySaveSlots::DisplayName(SlotId))
	                 : FString::Printf(TEXT("读取失败：%s"), *FactorySaveSlots::DisplayName(SlotId));
	if (bOk)
	{
		CloseMenu();
		if (HudWidget != nullptr)
		{
			HudWidget->RefreshFromSimulation();
		}
	}
	return bOk;
}

void AFactoryPlayerController::ReturnToMainMenu()
{
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		Flow->RequestMainMenu(TEXT("player main menu"));
		return;
	}
	OpenMainMenu();
}

void AFactoryPlayerController::QuitGameWithAutoSave()
{
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		Flow->RequestQuit(TEXT("player quit"));
		return;
	}
	UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
}

void AFactoryPlayerController::ApplySurvivalSlow()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	AFactoryCharacter* MyCharacter = Cast<AFactoryCharacter>(GetPawn());
	if (MyCharacter == nullptr)
	{
		return;
	}

	// S16 → S45：火山/海洋原本是「可远观、不深入」的硬边界（移速 ×0.35）。S45 移除移速压制，
	// 改成自然呈现：深海持续溺水伤害、火山持续高温伤害（不阻止深入，但深入要付代价）。
	// 0.5 s 采样一次群系权重：进深处 = 海洋权重 >= 160 且低于海平面 1 m；火山权重 >= 120
	// 且高于 15 m。zone 编号/日志/HUD 文案都保留（world.envzone 验收仍读 GetEnvironmentZone）。
	const UWorld* OwnerWorld = GetWorld();
	const double NowSeconds = OwnerWorld != nullptr ? OwnerWorld->GetTimeSeconds() : 0.0;
	if (NowSeconds - EnvLastSampleSeconds >= 0.5)
	{
		EnvLastSampleSeconds = NowSeconds;
		const FVector Location = MyCharacter->GetActorLocation();
		const int32 TileX = FMath::FloorToInt(Location.X / BuildTileSizeCm);
		const int32 TileY = FMath::FloorToInt(Location.Y / BuildTileSizeCm);
		const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
		const World::WorldGen::BiomeWeights Weights = Runtime.GetTerrain().SampleBiomeWeights(TileX, TileY);
		const int32 HeightCm = Runtime.GroundHeightCm(TileX, TileY);
		int32 NewZone = 0;
		if (static_cast<int32>(Weights[World::WorldGen::Biome::Ocean]) >= 160 && HeightCm < -100)
		{
			NewZone = 1;
		}
		else if (static_cast<int32>(Weights[World::WorldGen::Biome::Volcano]) >= 120 && HeightCm > 1000)
		{
			NewZone = 2;
		}
		if (NewZone != EnvironmentZone)
		{
			const int32 PreviousZone = EnvironmentZone;
			EnvironmentZone = NewZone;
			const TCHAR* Label = NewZone == 1 ? TEXT("深海") : NewZone == 2 ? TEXT("火山") : TEXT("");
			if (NewZone != 0)
			{
				EnvZoneEnterSeconds = NowSeconds;
				EnvLastDamageSeconds = NowSeconds;
				UE_LOG(LogWorldPC, Display,
				       TEXT("[S45] environment zone enter: zone=%s tile=(%d,%d) height=%.1fm "
				            "effect=%s speed=100%%"),
				       Label, TileX, TileY, static_cast<float>(HeightCm) / 100.0f,
				       NewZone == 1 ? TEXT("drowning") : TEXT("heat"));
				if (HudWidget != nullptr)
				{
					HudWidget->ShowToast(NewZone == 1
					                         ? FString(TEXT("深海：生命持续流失 —— 尽快脱离"))
					                         : FString(TEXT("火山高温：生命持续流失 —— 尽快脱离")),
					                     5.0f);
				}
			}
			else if (PreviousZone != 0)
			{
				UE_LOG(LogWorldPC, Display,
				       TEXT("[S45] environment zone leave: tile=(%d,%d) damage_ticks=%d"), TileX, TileY,
				       EnvDamageTicks);
			}
		}
		else if (EnvironmentZone != 0 && NowSeconds - EnvZoneEnterSeconds > 12.0)
		{
			EnvZoneEnterSeconds = NowSeconds;
			if (HudWidget != nullptr)
			{
				HudWidget->ShowToast(EnvironmentZone == 1
				                         ? FString(TEXT("深海：生命持续流失（尽快脱离）"))
				                         : FString(TEXT("火山高温：生命持续流失（尽快脱离）")),
				                     3.0f);
			}
		}

		// S45：环境伤害（自然呈现的代价）。每 EnvDamageIntervalSeconds 扣 1 点生命：不阻止玩家
		// 深入，但持续待下去会真的掉血；HUD 文案与日志同步。走 Sim 现有 ApplyFallDamage 通道
		// （只扣生命、不过护盾），不碰 Core 的伤害判定与存档格式。
		constexpr double EnvDamageIntervalSeconds = 6.0;
		if (EnvironmentZone != 0 && NowSeconds - EnvLastDamageSeconds >= EnvDamageIntervalSeconds)
		{
			EnvLastDamageSeconds = NowSeconds;
			const int32 Before = static_cast<int32>(Sim->GetSurvival().GetHealth());
			Sim->ApplyFallDamage(1, 0.0f);
			const int32 After = static_cast<int32>(Sim->GetSurvival().GetHealth());
			++EnvDamageTicks;
			EnvLastDamageHealthBefore = Before;
			EnvLastDamageHealthAfter = After;
			UE_LOG(LogWorldPC, Display,
			       TEXT("[S45] environment damage: zone=%s tick=%d hp=%d->%d tile=(%d,%d)"),
			       EnvironmentZone == 1 ? TEXT("ocean") : TEXT("volcano"), EnvDamageTicks, Before,
			       After, TileX, TileY);
		}
	}

	// S14：护盾归零 → 走速/冲刺 ×0.5（由角色统一应用，飞行 Pawn 的 FloatingPawnMovement 已移除）。
	// S45：环境边界不再乘 0.35（移速压制已删除；深水/火山改为持续伤害 + HUD 文案）。
	MyCharacter->SetSurvivalSpeedMultiplier(Sim->GetSurvival().GetSpeedMultiplier());
}

void AFactoryPlayerController::StartNextResearch()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	FString Message;
	Sim->StartResearchNext(Message);
	if (HudWidget != nullptr)
	{
		HudWidget->ShowToast(Message, 4.0f);
	}
	UE_LOG(LogWorldPC, Display, TEXT("[S8] T research: %s"), *Message);
}

void AFactoryPlayerController::QuickSave()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr)
	{
		return;
	}
	FString Message;
	Sim->QuickSave(Message);
	if (HudWidget != nullptr)
	{
		HudWidget->ShowToast(Message, 4.0f);
	}
}

void AFactoryPlayerController::QuickLoad()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr)
	{
		return;
	}
	FString Message;
	Sim->QuickLoad(Message);
	if (HudWidget != nullptr)
	{
		HudWidget->ShowToast(Message, 5.0f);
		HudWidget->RefreshFromSimulation();
	}
}

void AFactoryPlayerController::OnCycleRecipeKey()
{
	CycleRecipeAtCursor();
}

void AFactoryPlayerController::CycleRecipeAtCursor()
{
	if (!bBuildCameraActive || IsInventoryOpen())
	{
		return;
	}
	int32 X = 0;
	int32 Y = 0;
	if (GetMouseTile(X, Y))
	{
		CycleRecipeAtTile(X, Y);
	}
}

bool AFactoryPlayerController::CycleRecipeAtTile(int32 X, int32 Y)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady() || Sim->GetBuildSystem() == nullptr)
	{
		return false;
	}
	FString Message;
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	const World::Sim::Machine* Machine = World.FindMachineAt(X, Y);
	if (Machine == nullptr)
	{
		Message = TEXT("F RECIPE: no machine at cursor");
	}
	else
	{
		std::vector<std::uint16_t> Recipes;
		for (const World::Data::RecipeDef& Recipe : World::Data::Recipes)
		{
			if (Machine->RecipeFits(Recipe) &&
			    World::Game::IsRecipeUnlocked(World, Recipe.Id))
			{
				Recipes.push_back(Recipe.Id);
			}
		}
		if (Recipes.empty())
		{
			Message = FString::Printf(TEXT("F RECIPE: no unlocked recipe fits %s"),
			                          UTF8_TO_TCHAR(World::Sim::LookupMachine(Machine->DefId) != nullptr
			                                            ? std::string(World::Sim::LookupMachine(Machine->DefId)->Key).c_str()
			                                            : "machine"));
		}
		else
		{
			std::sort(Recipes.begin(), Recipes.end());
			auto Found = std::find(Recipes.begin(), Recipes.end(), Machine->RecipeId);
			const std::size_t NextIndex =
			    Found == Recipes.end() ? 0
			                           : (static_cast<std::size_t>(std::distance(Recipes.begin(), Found)) + 1) %
			                                 Recipes.size();
			const std::uint16_t NextRecipe = Recipes[NextIndex];
			std::string Error;
			if (Sim->GetBuildSystem()->SetRecipeAt(Machine->X, Machine->Y, NextRecipe, &Error))
			{
				const World::Data::RecipeDef* Recipe = World::Sim::LookupRecipe(NextRecipe);
				Message = FString::Printf(
				    TEXT("RECIPE %s (%s)"), Recipe != nullptr ? UTF8_TO_TCHAR(std::string(Recipe->Key).c_str())
				                                              : TEXT("?"),
				    Recipe != nullptr ? UTF8_TO_TCHAR(std::string(Recipe->Name).c_str()) : TEXT(""));
			}
			else
			{
				Message = FString::Printf(TEXT("F RECIPE failed: %s"), UTF8_TO_TCHAR(Error.c_str()));
			}
		}
	}
	if (HudWidget != nullptr)
	{
		HudWidget->ShowToast(Message, 3.0f);
	}
	UE_LOG(LogWorldPC, Display, TEXT("[S8] %s"), *Message);
	return true;
}

FString AFactoryPlayerController::GetBuildStatusText() const
{
	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return TEXT("BUILD: --");
	}
	const World::Game::FBuildSystem* Builder = Sim->GetBuildSystem();
	const World::Game::FBuildDef* Def = Builder->GetSelectedDef();
	if (Def == nullptr)
	{
		return TEXT("BUILD: --");
	}
	FString CostText;
	const World::Game::FBuildCost& Cost = World::Game::GetBuildCost(Def->ItemId);
	for (int32 Index = 0; Index < Cost.Count; ++Index)
	{
		const World::Sim::ItemStack& Part = Cost.Parts[Index];
		if (Part.ItemId == World::Data::InvalidId)
		{
			continue;
		}
		const World::Data::ItemDef* PartDef = World::Sim::LookupItem(Part.ItemId);
		if (!CostText.IsEmpty())
		{
			CostText += TEXT(", ");
		}
		CostText += FString::Printf(TEXT("%s x%d"),
		                            PartDef != nullptr ? UTF8_TO_TCHAR(std::string(PartDef->Key).c_str())
		                                               : TEXT("item"),
		                            static_cast<int32>(Part.Count));
	}
	return FString::Printf(
	    TEXT("BUILD [%d/%d] %s  ROT %d  COST %s  |  V camera  R rotate  X demolish  RMB interact  Q drop  F recipe  "
	         "T research  K save  L load  H help  E inventory"),
	    Builder->GetSelectedIndex() + 1, World::Game::BuildDefCount,
	    UTF8_TO_TCHAR(Def->Label), static_cast<int32>(Builder->GetRotation()), *CostText);
}

FString AFactoryPlayerController::GetBuildStatusTextCN() const
{
	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return TEXT("建造：--");
	}
	const World::Game::FBuildSystem* Builder = Sim->GetBuildSystem();
	const World::Game::FBuildDef* Def = Builder->GetSelectedDef();
	if (Def == nullptr)
	{
		return TEXT("建造：未选择建筑");
	}
	const World::Data::ItemDef* Item = World::Sim::LookupItem(Def->ItemId);
	const FString Name = Item != nullptr ? FactoryUI::ItemName(Def->ItemId)
	                                     : UTF8_TO_TCHAR(Def->Label);
	const World::Game::FBuildCost& Cost = World::Game::GetBuildCost(Def->ItemId);
	FString CostText;
	for (int32 Index = 0; Index < Cost.Count; ++Index)
	{
		const World::Sim::ItemStack& Part = Cost.Parts[Index];
		if (Part.ItemId == World::Data::InvalidId)
		{
			continue;
		}
		if (!CostText.IsEmpty())
		{
			CostText += TEXT("、");
		}
		CostText += FString::Printf(TEXT("%s×%u"), *FactoryUI::ItemName(Part.ItemId),
		                            static_cast<unsigned>(Part.Count));
	}
	FString Text = FString::Printf(TEXT("建造 [%d/%d] %s　朝向 %d°"),
	                               Builder->GetSelectedIndex() + 1, World::Game::BuildDefCount, *Name,
	                               static_cast<int32>(Builder->GetRotation()));
	if (!CostText.IsEmpty())
	{
		Text += FString::Printf(TEXT("　消耗 %s"), *CostText);
	}
	return Text;
}

FString AFactoryPlayerController::GetGhostStatusTextCN() const
{
	if (!bBuildCameraActive)
	{
		return TEXT("俯视建造视角");
	}
	if (HudWidget != nullptr && HudWidget->IsAnyOverlayOpen())
	{
		return TEXT("面板打开中（Esc 关闭）");
	}
	if (bDemolishMode)
	{
		return TEXT("拆除模式：左键点击或拖动框选");
	}
	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return FString();
	}
	const World::Game::FGhostState& Ghost = Sim->GetBuildSystem()->GetGhost();
	if (!Ghost.bVisible)
	{
		return TEXT("把鼠标移到地面选择位置");
	}
	const FString Name =
	    Ghost.Def != nullptr
	        ? (World::Sim::LookupItem(Ghost.Def->ItemId) != nullptr
	               ? FactoryUI::ItemName(Ghost.Def->ItemId)
	               : UTF8_TO_TCHAR(Ghost.Def->Label))
	        : TEXT("建筑");
	if (Ghost.bValid)
	{
		return FString::Printf(TEXT("放置 %s  %d×%d @(%d,%d) — 可放置"), *Name, Ghost.Width,
		                       Ghost.Height, Ghost.X, Ghost.Y);
	}
	FString Text = FString::Printf(TEXT("无法放置 %s @(%d,%d)：%s"), *Name, Ghost.X, Ghost.Y,
	                               *FactoryUI::TranslateBuildReason(
	                                   UTF8_TO_TCHAR(Ghost.Reason.c_str())));
	if (!Ghost.MissingText.empty())
	{
		Text += FString::Printf(TEXT("　缺少 %s"),
		                        *FactoryUI::TranslateItemList(UTF8_TO_TCHAR(Ghost.MissingText.c_str())));
	}
	return Text;
}

FString AFactoryPlayerController::GetMachineHintTextCN() const
{
	if (HudWidget != nullptr && HudWidget->IsMachinePanelOpen())
	{
		return TEXT("机器面板已打开");
	}
	if (HudWidget != nullptr && HudWidget->IsAnyOverlayOpen())
	{
		return FString();
	}
	// S18：第一/第三人称下用准心目标提示；建造相机仍用鼠标格/最近机器。
	if (!bBuildCameraActive)
	{
		return bHasInteractTarget
		           ? FString::Printf(TEXT("%s　·　%s"), *InteractTargetName, *InteractHint)
		           : FString();
	}
	int32 X = 0;
	int32 Y = 0;
	if (!FindMachineTarget(X, Y))
	{
		return bBuildCameraActive ? TEXT("把鼠标移到机器上查看机器面板") : FString();
	}
	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return FString();
	}
	const World::Sim::Machine* Machine = Sim->GetRuntime().GetWorld().FindMachineAt(X, Y);
	if (Machine == nullptr)
	{
		return FString();
	}
	return FString::Printf(TEXT("%s @(%d,%d)　按 G 打开机器面板"),
	                       *FactoryUI::MachineName(Machine->DefId), Machine->X, Machine->Y);
}

FString AFactoryPlayerController::GetGhostStatusText() const
{
	if (!bBuildCameraActive)
	{
		return TEXT("PRESS V FOR BUILD CAMERA");
	}
	if (IsInventoryOpen())
	{
		return TEXT("INVENTORY OPEN");
	}
	if (bDemolishMode)
	{
		return TEXT("DEMOLISH: CLICK OR DRAG A RECT TO REMOVE (Q TO EXIT)");
	}
	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		return FString();
	}
	const World::Game::FGhostState& Ghost = Sim->GetBuildSystem()->GetGhost();
	if (!Ghost.bVisible)
	{
		return FString();
	}
	const TCHAR* Key = Ghost.Def != nullptr ? UTF8_TO_TCHAR(Ghost.Def->Key) : TEXT("--");
	if (Ghost.bValid)
	{
		return FString::Printf(TEXT("PLACE %s %dx%d at (%d,%d) - READY"), Key, Ghost.Width,
		                       Ghost.Height, Ghost.X, Ghost.Y);
	}
	FString Text = FString::Printf(TEXT("CANNOT PLACE %s at (%d,%d): %s"), Key, Ghost.X, Ghost.Y,
	                               UTF8_TO_TCHAR(Ghost.Reason.c_str()));
	if (!Ghost.MissingText.empty())
	{
		Text += FString::Printf(TEXT("  MISSING %s"), UTF8_TO_TCHAR(Ghost.MissingText.c_str()));
	}
	return Text;
}

void AFactoryPlayerController::SelectBuild0()
{
	SelectBuildIndex(0);
}
void AFactoryPlayerController::SelectBuild1()
{
	SelectBuildIndex(1);
}
void AFactoryPlayerController::SelectBuild2()
{
	SelectBuildIndex(2);
}
void AFactoryPlayerController::SelectBuild3()
{
	SelectBuildIndex(3);
}
void AFactoryPlayerController::SelectBuild4()
{
	SelectBuildIndex(4);
}
void AFactoryPlayerController::SelectBuild5()
{
	SelectBuildIndex(5);
}
void AFactoryPlayerController::SelectBuild6()
{
	SelectBuildIndex(6);
}
void AFactoryPlayerController::SelectBuild7()
{
	SelectBuildIndex(7);
}
void AFactoryPlayerController::SelectBuild8()
{
	SelectBuildIndex(8);
}
void AFactoryPlayerController::SelectBuild9()
{
	SelectBuildIndex(9);
}
void AFactoryPlayerController::CycleBuildPrev()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim != nullptr && Sim->GetBuildSystem() != nullptr)
	{
		// 清单 8/9/10：筛选态下只在可见项内循环。
		Sim->GetBuildSystem()->CycleSelectionInFilter(-1);
		SelectBuildIndex(Sim->GetBuildSystem()->GetSelectedIndex());
	}
}
void AFactoryPlayerController::CycleBuildNext()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim != nullptr && Sim->GetBuildSystem() != nullptr)
	{
		Sim->GetBuildSystem()->CycleSelectionInFilter(1);
		SelectBuildIndex(Sim->GetBuildSystem()->GetSelectedIndex());
	}
}

void AFactoryPlayerController::CycleBuildFilterNext()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim != nullptr && Sim->GetBuildSystem() != nullptr)
	{
		const World::Game::EBuildFilter Filter = Sim->GetBuildSystem()->CycleBuildFilter(1);
		UE_LOG(LogTemp, Log, TEXT("[S7] build filter next: %s"),
		       UTF8_TO_TCHAR(World::Game::BuildFilterName(Filter)));
	}
}

void AFactoryPlayerController::CycleBuildFilterPrev()
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim != nullptr && Sim->GetBuildSystem() != nullptr)
	{
		const World::Game::EBuildFilter Filter = Sim->GetBuildSystem()->CycleBuildFilter(-1);
		UE_LOG(LogTemp, Log, TEXT("[S7] build filter prev: %s"),
		       UTF8_TO_TCHAR(World::Game::BuildFilterName(Filter)));
	}
}
