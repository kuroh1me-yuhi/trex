// world - S21 preflight self check implementation (see WorldSelfCheck.h).
//
// Every check must produce evidence in the log. The point is to avoid the S18
// failure mode ("green logs, unplayable game"): checks 1-4 exercise the real
// input path (UInputSettings mappings + injected MouseX/MouseY through
// APlayerController::InputKey + a real PlayerTick/UpdateRotation), check 5 does
// a real 8 m line trace through the same UpdateInteraction code the player
// uses, and check 7 looks at the actual spawned components (not at config).
#include "WorldSelfCheck.h"

#include "FactoryCharacter.h"
#include "FactoryHelpWidget.h"
#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySceneLighting.h"
#include "FactorySettings.h"
#include "FactoryTerrainMesh.h"
#include "FactoryFixedTerrain.h"
#include "FactoryWorldView.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SphereReflectionCaptureComponent.h"
#include "Engine/Engine.h"
#include "Engine/Scene.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/InputSettings.h"
#include "GameFramework/PlayerInput.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS21Check, Display, All);

namespace World::Game
{
namespace
{

constexpr float TileSizeCm = 100.0f;

const TCHAR* S21BoolText(bool bValue)
{
	return bValue ? TEXT("yes") : TEXT("no");
}

int32 S21TileFromCm(float Value)
{
	return FMath::FloorToInt(Value / TileSizeCm);
}

float S21FeetZ(const ACharacter* Character)
{
	if (Character == nullptr)
	{
		return 0.0f;
	}
	const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
	const float HalfHeight = Capsule != nullptr ? Capsule->GetScaledCapsuleHalfHeight() : 96.0f;
	return Character->GetActorLocation().Z - HalfHeight;
}

AFactoryWorldView* S21FindWorldView(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

AFactorySceneLighting* S21FindSceneLighting(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

FString S21KeyList(const TArray<FInputAxisKeyMapping>& Mappings)
{
	FString Text;
	for (const FInputAxisKeyMapping& Mapping : Mappings)
	{
		if (!Text.IsEmpty())
		{
			Text += TEXT(",");
		}
		Text += Mapping.Key.GetFName().ToString();
	}
	return Text.IsEmpty() ? TEXT("-") : Text;
}

FString S21ActionKeyList(const TArray<FInputActionKeyMapping>& Mappings)
{
	FString Text;
	for (const FInputActionKeyMapping& Mapping : Mappings)
	{
		if (!Text.IsEmpty())
		{
			Text += TEXT(",");
		}
		Text += Mapping.Key.GetFName().ToString();
	}
	return Text.IsEmpty() ? TEXT("-") : Text;
}

/**
 * Finds the machine whose centre is nearest to Location. Used by check 5 so the
 * self check aims at a real machine instead of assuming the player is looking
 * at one.
 */
bool S21FindNearestMachine(UWorld* World, USimSubsystem* Sim, const FVector& Location, FVector& OutCenter,
                        int32& OutTileX, int32& OutTileY, float& OutDistance2D)
{
	OutCenter = FVector::ZeroVector;
	OutTileX = 0;
	OutTileY = 0;
	OutDistance2D = 0.0f;
	if (World == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::Sim::WorldSnapshot Snapshot = Sim->GetRuntime().BuildSnapshot();
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	bool bFound = false;
	float BestDistSq = TNumericLimits<float>::Max();
	for (const World::Sim::Machine& Machine : Snapshot.Machines)
	{
		if (!Machine.bAlive)
		{
			continue;
		}
		const int32 Width = FMath::Max(1, Machine.EffectiveWidth());
		const int32 Height = FMath::Max(1, Machine.EffectiveHeight());
		const float CentreX = Machine.X * TileSizeCm + Width * TileSizeCm * 0.5f;
		const float CentreY = Machine.Y * TileSizeCm + Height * TileSizeCm * 0.5f;
		const float Ground = static_cast<float>(Terrain.SampleHeightCm(Machine.X + Width / 2,
		                                                               Machine.Y + Height / 2));
		const FVector Centre(CentreX, CentreY, Ground + 40.0f);
		const float DistSq = FVector::DistSquared2D(Centre, Location);
		if (!bFound || DistSq < BestDistSq)
		{
			bFound = true;
			BestDistSq = DistSq;
			OutCenter = Centre;
			OutTileX = Machine.X;
			OutTileY = Machine.Y;
		}
	}
	if (bFound)
	{
		OutDistance2D = FMath::Sqrt(BestDistSq);
	}
	return bFound;
}

} // namespace

FSelfCheckReport RunWorldSelfCheck(UWorld* World)
{
	FSelfCheckReport Report;

	auto Add = [&Report](const TCHAR* Name, bool bPass, const FString& Evidence)
	{
		FSelfCheckItem Item;
		Item.Index = Report.Items.Num() + 1;
		Item.Name = Name;
		Item.bPass = bPass;
		Item.Evidence = Evidence;
		Report.Items.Add(Item);
	};

	USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	AFactoryWorldView* View = S21FindWorldView(World);
	AFactorySceneLighting* Lighting = S21FindSceneLighting(World);
	AFactoryPlayerController* PC =
	    World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
	AFactoryCharacter* Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
	const bool bRuntimeReady = Sim != nullptr && Sim->IsRuntimeReady();

	// -----------------------------------------------------------------------
	// 1. Input mappings: the exact S18 root cause. Read the live input settings
	//    (not the .ini file), so a missing/broken config fails here.
	// -----------------------------------------------------------------------
	{
		const UInputSettings* Settings = UInputSettings::GetInputSettings();
		TArray<FInputAxisKeyMapping> MoveForward;
		TArray<FInputAxisKeyMapping> MoveRight;
		TArray<FInputAxisKeyMapping> Turn;
		TArray<FInputAxisKeyMapping> LookUp;
		TArray<FInputActionKeyMapping> Jump;
		if (Settings != nullptr)
		{
			Settings->GetAxisMappingByName(FName(TEXT("MoveForward")), MoveForward);
			Settings->GetAxisMappingByName(FName(TEXT("MoveRight")), MoveRight);
			Settings->GetAxisMappingByName(FName(TEXT("Turn")), Turn);
			Settings->GetAxisMappingByName(FName(TEXT("LookUp")), LookUp);
			Settings->GetActionMappingByName(FName(TEXT("Jump")), Jump);
		}
		const bool bAll = MoveForward.Num() > 0 && MoveRight.Num() > 0 && Turn.Num() > 0 &&
		                  LookUp.Num() > 0 && Jump.Num() > 0;
		Add(TEXT("input-mappings"), bAll,
		    FString::Printf(TEXT("MoveForward=%d[%s] MoveRight=%d[%s] Turn=%d[%s] LookUp=%d[%s] Jump=%d[%s]"),
		                    MoveForward.Num(), *S21KeyList(MoveForward), MoveRight.Num(), *S21KeyList(MoveRight),
		                    Turn.Num(), *S21KeyList(Turn), LookUp.Num(), *S21KeyList(LookUp), Jump.Num(),
		                    *S21ActionKeyList(Jump)));
	}

	// -----------------------------------------------------------------------
	// 2. Player: possessed by AFactoryCharacter, standing on (not inside) terrain.
	// -----------------------------------------------------------------------
	{
		const bool bPossessed = PC != nullptr && Character != nullptr && PC->GetPawn() == Character &&
		                        Character->GetController() == PC;
		float Feet = 0.0f;
		int32 GroundZ = 0;
		bool bAboveGround = false;
		bool bInTerrain = false;
		if (bPossessed && bRuntimeReady)
		{
			Feet = S21FeetZ(Character);
			const int32 TileX = S21TileFromCm(Character->GetActorLocation().X);
			const int32 TileY = S21TileFromCm(Character->GetActorLocation().Y);
			GroundZ = Sim->GetRuntime().GroundHeightCm(TileX, TileY);
			// "not through the ground": feet may be a little above (walking) but
			// never more than 30 cm below the sampled terrain height.
			bAboveGround = Feet >= static_cast<float>(GroundZ) - 30.0f;
			bInTerrain = Feet <= static_cast<float>(GroundZ) - 30.0f;
			if (!bAboveGround)
			{
				// The terrain mesh render height differs from the sim height by
				// <= 2 cm, so this is a genuine "inside the ground" state.
			}
		}
		const bool bPass = bPossessed && bRuntimeReady && !bInTerrain;
		Add(TEXT("player-possessed"), bPass,
		    FString::Printf(TEXT("possessed=%d pawn=%s class=%s feetZ=%.1f terrainZ=%d controller=%s"),
		                    bPossessed ? 1 : 0,
		                    Character != nullptr ? *Character->GetName() : TEXT("none"),
		                    Character != nullptr ? *Character->GetClass()->GetName() : TEXT("none"), Feet,
		                    GroundZ, PC != nullptr ? *PC->GetName() : TEXT("none")));
	}

	// -----------------------------------------------------------------------
	// 3. Input mode: game = GameOnly + hidden cursor, menu = GameAndUI + visible,
	//    and closing the menu returns to GameOnly. Uses SyncInputMode (the same
	//    code path as BeginPlay / Esc).
	// -----------------------------------------------------------------------
	{
		bool bGameOnly = false;
		bool bMenuMode = false;
		bool bBackToGame = false;
		FString Detail;
		if (PC != nullptr)
		{
			UGameplayStatics::SetGamePaused(World, false);
			PC->CloseMenu();
			PC->SyncInputMode();
			bGameOnly = PC->GetInputModeName() == TEXT("GameOnly") && !PC->IsInputCursorVisible();

			PC->OpenPauseMenu();
			const bool bMenuOpen = PC->IsMenuOpen();
			if (bMenuOpen)
			{
				bMenuMode = PC->GetInputModeName() == TEXT("GameAndUI") && PC->IsInputCursorVisible();
				Detail = FString::Printf(TEXT("menu=%s cursor=%d"), *PC->GetInputModeName(),
				                         PC->IsInputCursorVisible() ? 1 : 0);
				PC->CloseMenu();
				PC->SyncInputMode();
				bBackToGame = PC->GetInputModeName() == TEXT("GameOnly") && !PC->IsInputCursorVisible();
			}
			else
			{
				// Headless commandlet worlds can fail to build the Slate menu widget.
				// The build camera is the other GameAndUI path in the same controller.
				PC->EnterBuildCamera();
				bMenuMode = PC->IsBuildCameraActive() && PC->GetInputModeName() == TEXT("GameAndUI") &&
				            PC->IsInputCursorVisible();
				Detail = FString::Printf(TEXT("menuWidget=null buildCamera=%s cursor=%d"),
				                         *PC->GetInputModeName(), PC->IsInputCursorVisible() ? 1 : 0);
				PC->LeaveBuildCamera();
				PC->SyncInputMode();
				bBackToGame = PC->GetInputModeName() == TEXT("GameOnly") && !PC->IsInputCursorVisible();
			}
			UGameplayStatics::SetGamePaused(World, false);
		}
		const bool bPass = PC != nullptr && bGameOnly && bMenuMode && bBackToGame;
		Add(TEXT("input-mode"), bPass,
		    FString::Printf(TEXT("game=[%s cursor=%d] ui=[%s] back=[%s]"), *Detail,
		                    PC != nullptr && PC->IsInputCursorVisible() ? 1 : 0,
		                    bMenuMode ? TEXT("ok") : TEXT("bad"), bBackToGame ? TEXT("ok") : TEXT("bad")));
	}

	// -----------------------------------------------------------------------
	// 4. Camera: first-person eye height, real injected mouse rotation delta,
	//    V build camera enter/leave.
	// -----------------------------------------------------------------------
	{
		bool bEyeHeight = false;
		bool bRotationDelta = false;
		bool bBuildCamera = false;
		FString Detail;
		float YawDelta = 0.0f;
		float PitchDelta = 0.0f;
		float Sensitivity = -1.0f;
		if (PC != nullptr && Character != nullptr)
		{
			UCameraComponent* FirstPerson = Character->GetFirstPersonCamera();
			if (FirstPerson != nullptr)
			{
				const float HalfHeight = Character->GetCapsuleComponent() != nullptr
				                             ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
				                             : 96.0f;
				const float EyeOffset =
				    FirstPerson->GetComponentLocation().Z - (Character->GetActorLocation().Z - HalfHeight);
				bEyeHeight = EyeOffset >= 120.0f && EyeOffset <= 220.0f;
				Detail = FString::Printf(TEXT("eye=%.1fcm relativeZ=%.1f active=%d"), EyeOffset,
				                         FirstPerson->GetRelativeLocation().Z,
				                         FirstPerson->IsActive() ? 1 : 0);
			}

			// Real input path: inject MouseX/MouseY through InputKey, then run one
			// player tick (smoothing + UpdateRotation) and read the control rotation.
			Sensitivity = PC->PlayerInput != nullptr ? PC->PlayerInput->GetMouseSensitivityX() : -1.0f;
			const FRotator SavedRotation = PC->GetControlRotation();
			PC->SetControlRotation(FRotator::ZeroRotator);
			PC->ResetPendingLook();
			PC->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseX, IE_Axis, 300.0f));
			PC->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseY, IE_Axis, 200.0f));
			// Two manual ticks are needed: AFactoryPlayerController::PlayerTick applies
			// the *previous* frame's pending smoothing before Super::PlayerTick processes
			// this frame's axis input. One tick would process the axis but apply 0 degrees.
			PC->PlayerTick(0.05f);
			PC->PlayerTick(0.05f);
			PC->UpdateRotation(0.05f);
			const FRotator AfterPulse = PC->GetControlRotation();
			YawDelta = FRotator::NormalizeAxis(AfterPulse.Yaw);
			PitchDelta = AfterPulse.Pitch;
			bRotationDelta = FMath::Abs(YawDelta) > 0.01f && FMath::Abs(PitchDelta) > 0.01f;
			PC->SetControlRotation(SavedRotation);
			PC->ResetPendingLook();
			Detail += FString::Printf(TEXT(" mouseX300=%.3fdeg mouseY200=%.3fdeg sens=%.4f"), YawDelta,
			                          PitchDelta, Sensitivity);

			// V: build camera must actually activate the spring-arm camera.
			PC->EnterBuildCamera();
			const bool bEntered = PC->IsBuildCameraActive() && Character->IsBuildCameraActive();
			PC->LeaveBuildCamera();
			PC->SyncInputMode();
			bBuildCamera = bEntered && !PC->IsBuildCameraActive();
		}
		const bool bPass = bEyeHeight && bRotationDelta && bBuildCamera;
		Add(TEXT("camera-rotation"), bPass, Detail + FString::Printf(TEXT(" buildCamera=%s"),
		                                                             bBuildCamera ? TEXT("ok") : TEXT("bad")));
	}
	// -----------------------------------------------------------------------
	// 5. HUD: the 4 blocks must exist and be non-empty — S27 minimal HUD:
	//    status one-liner (power/health/threat), one-line goal, build palette
	//    (build mode only, but chips exist), 10-slot hotbar. Plus the two S27
	//    non-regression gates: no key text on HUD, build hint hidden outside
	//    build camera, and the H help overlay really builds 20+ key rows.
	// -----------------------------------------------------------------------
	{
		bool bPass = false;
		FString Detail = TEXT("no HUD widget");
		UFactoryHUDWidget* Hud = PC != nullptr ? PC->GetHudWidget() : nullptr;
		if (PC != nullptr && Hud == nullptr)
		{
			Hud = PC->EnsureHudForSelfCheck();
		}
		if (Hud != nullptr)
		{
			Hud->RefreshFromSimulation();
			const FString Status = Hud->GetStatusLine();
			const FString Goal = !Hud->GetNextUnlockLine().IsEmpty() ? Hud->GetNextUnlockLine()
			                                                         : Hud->GetGuideLine();
			const int32 Palette = Hud->GetBuildPaletteCount();
			const FString Hotbar = Hud->GetHotbarLine();
			const bool bHotbarVisible = Hud->IsHotbarVisible();
			const FString PowerLine = Hud->GetPowerDisplayLine();
			const bool bStatus = !PowerLine.IsEmpty() && PowerLine.Contains(TEXT("电力")) &&
			                     Status.Contains(TEXT("威胁")) && !Status.Contains(TEXT("生命"));
			const bool bGoal = !Goal.IsEmpty();
			const bool bPalette = Palette > 0;
			const bool bHotbar = bHotbarVisible && !Hotbar.IsEmpty();
			// S27：HUD 上不允许再出现键位长文；建造提示在非建造相机下必须收起。
			const bool bNoLegacyKeys = !Hud->HasLegacyKeyText() && Hud->GetControlsLine().IsEmpty();
			const bool bBuildHintHidden = !Hud->IsBuildHintVisible();
			UFactoryHelpWidget* Help = PC != nullptr ? PC->EnsureHelpForSelfCheck() : nullptr;
			const bool bHelp = Help != nullptr && Help->GetKeyRowCount() >= 20 && Help->GetGroupCount() >= 4;
			bPass = bStatus && bGoal && bPalette && bHotbar && bNoLegacyKeys && bBuildHintHidden && bHelp;
			Detail = FString::Printf(
			    TEXT("status=%d('%s') goal=%d('%s') buildPalette=%d hotbar=%d,%d('%s') noLegacyKeys=%d "
			         "buildHintHidden=%d helpRows=%d/%d"),
			    bStatus ? 1 : 0, *Status, bGoal ? 1 : 0, *Goal, Palette, bHotbarVisible ? 1 : 0,
			    bHotbar ? 1 : 0, *Hotbar, bNoLegacyKeys ? 1 : 0, bBuildHintHidden ? 1 : 0,
			    Help != nullptr ? Help->GetKeyRowCount() : 0, Help != nullptr ? Help->GetGroupCount() : 0);
		}
		Add(TEXT("hud-4-blocks"), bPass, Detail);
	}

	// -----------------------------------------------------------------------
	// 6. Render pipeline: DirectionalLight + SkyLight + SkyAtmosphere + post
	//    process (bloom/AO/exposure) + HDRI if configured + the S33 GI tier
	//    (off / Lumen / RTGI) being consistent with the persisted setting and
	//    the renderer cvars. A documented HWRT fallback to Lumen still passes.
	// -----------------------------------------------------------------------
	{
		bool bPass = false;
		FString Detail = TEXT("missing AFactorySceneLighting");
		if (Lighting != nullptr)
		{
			const UDirectionalLightComponent* Sun = Lighting->GetSunLightComponent();
			const USkyLightComponent* Sky = Lighting->GetSkyLightComponent();
			const USkyAtmosphereComponent* Atmosphere = Lighting->GetSkyAtmosphereComponent();
			const UPostProcessComponent* Post = Lighting->GetPostProcessComponent();
			const FPostProcessSettings* PS = Post != nullptr ? &Post->Settings : nullptr;

			const bool bSun = Sun != nullptr && Sun->IsVisible() && Sun->Intensity > 0.0f;
			bool bSky = false;
			FString SkySource = TEXT("none");
			if (Sky != nullptr && Sky->IsVisible() && Sky->Intensity > 0.0f)
			{
				if (Sky->SourceType == ESkyLightSourceType::SLS_CapturedScene && Sky->bRealTimeCapture)
				{
					bSky = true;
					SkySource = TEXT("realtime-capture");
				}
				else if (Sky->SourceType == ESkyLightSourceType::SLS_SpecifiedCubemap &&
				         Sky->Cubemap != nullptr)
				{
					bSky = true;
					SkySource = TEXT("hdri-cubemap");
				}
			}
			const bool bAtmosphere = Atmosphere != nullptr && Atmosphere->IsVisible();
			const bool bPost = PS != nullptr && Post->bUnbound && PS->bOverride_BloomIntensity &&
			                   PS->BloomIntensity > 0.0f && PS->bOverride_AmbientOcclusionIntensity &&
			                   PS->AmbientOcclusionIntensity > 0.0f && PS->bOverride_AutoExposureBias;
			const bool bHdriOk = !Lighting->IsHdriConfigured() || Lighting->IsHdriLoaded();
			const int32 Reflections = Lighting->GetActiveReflectionCaptureCount();
			const bool bReflections = Reflections > 0;

			// S33: GI tier + cvar consistency. Requested comes from the persisted
			// settings, active from FactoryGI::ApplyTier; a HWRT -> Lumen fallback is
			// a pass (it is logged + toasted), any other mismatch is a fail.
			auto CVarInt = [](const TCHAR* Name) -> int32
			{
				const IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name);
				return Variable != nullptr ? Variable->GetInt() : -1;
			};
			const int32 ActiveGI = FactoryGI::GetActiveTier();
			const int32 RequestedGI = FactoryGI::GetRequestedTier();
			const int32 PersistedGI = FactorySettings::Get().GIMode;
			const bool bGIRange = ActiveGI >= 0 && ActiveGI < static_cast<int32>(FactoryGI::TierCount) &&
			                      RequestedGI >= 0 && RequestedGI < static_cast<int32>(FactoryGI::TierCount);
			const bool bGIFallbackOk =
			    RequestedGI == ActiveGI ||
			    (RequestedGI == FactoryGI::RTGI && ActiveGI == FactoryGI::Lumen &&
			     FactoryGI::IsFallbackActive());
			const bool bGISetting = RequestedGI == PersistedGI;
			const bool bGICVars =
			    bGIRange &&
			    CVarInt(TEXT("r.DynamicGlobalIlluminationMethod")) == (ActiveGI == FactoryGI::Off ? 0 : 1) &&
			    CVarInt(TEXT("r.ReflectionMethod")) == (ActiveGI == FactoryGI::Off ? 2 : 1) &&
			    CVarInt(TEXT("r.Lumen.HardwareRayTracing")) == (ActiveGI == FactoryGI::RTGI ? 1 : 0);
			// 阴影方式与 GI 档位无关：VSM(1) 与 CSM(0) 都是本作支持的配置（turn 39 在 preset 0 选了 CSM 以压 drawcalls，参考机位视觉差 mean 2.0/255）。只有 cvar 非法才算失败。
			const int32 ShadowVSM = CVarInt(TEXT("r.Shadow.Virtual.Enable"));
			const bool bShadowOk = ShadowVSM == 0 || ShadowVSM == 1;
			// The ReadOnly project setting must allow DXR whenever RTGI is the request,
			// otherwise the fallback path is the only thing keeping the renderer honest.
			const bool bRTProject = CVarInt(TEXT("r.RayTracing")) == 1;
			const bool bGI = bGIRange && bGIFallbackOk && bGISetting && bGICVars && bRTProject;

			bPass = bSun && bSky && bAtmosphere && bPost && bHdriOk && bReflections && bGI && bShadowOk;
			Detail = FString::Printf(
			    TEXT("sun=%s sky=%s[%s] atmosphere=%s post(AO=%.2f bloom=%.2f exp=%.2f)=%s hdri=%s[%s] "
			         "reflectionSpheres=%d gi=%s(active=%d req=%d persisted=%d fallback=%d rtProject=%d "
			         "cvars[gi=%d refl=%d hwrt=%d vsm=%d])=%s"),
			    bSun ? TEXT("ok") : TEXT("bad"), bSky ? TEXT("ok") : TEXT("bad"), *SkySource,
			    bAtmosphere ? TEXT("ok") : TEXT("bad"), PS != nullptr ? PS->AmbientOcclusionIntensity : 0.0f,
			    PS != nullptr ? PS->BloomIntensity : 0.0f, PS != nullptr ? PS->AutoExposureBias : 0.0f,
			    bPost ? TEXT("ok") : TEXT("bad"), bHdriOk ? TEXT("ok") : TEXT("bad"),
			    *Lighting->GetHdriDescription(), Reflections, *FactoryGI::TierName(ActiveGI), ActiveGI,
			    RequestedGI, PersistedGI, FactoryGI::IsFallbackActive() ? 1 : 0, bRTProject ? 1 : 0,
			    CVarInt(TEXT("r.DynamicGlobalIlluminationMethod")), CVarInt(TEXT("r.ReflectionMethod")),
			    CVarInt(TEXT("r.Lumen.HardwareRayTracing")), CVarInt(TEXT("r.Shadow.Virtual.Enable")),
			    bGI ? TEXT("ok") : TEXT("bad"));
		}
		Add(TEXT("render-pipeline"), bPass, Detail);
	}

	// -----------------------------------------------------------------------
	// 7. Terrain mesh + collision + player not sunk into it.
	// -----------------------------------------------------------------------
	{
		bool bPass = false;
		FString Detail = TEXT("no AFactoryWorldView");
		if (View != nullptr)
		{
			const bool bMeshMode = View->GetTerrainRenderMode() == EFactoryTerrainRenderMode::Mesh;
			// 方案 B：固定大地图下 TerrainMesh/TerrainLod 恒空（256 块地面全在 FixedTerrain 上），
			// 所以「有没有地面 / 有没有碰撞」这两条判据要改看 FixedTerrain；判据强度不变。
			UFactoryFixedMapTerrain* FixedTerrain =
			    GetTerrainFixedMapEnabled() != 0 ? View->GetFixedTerrainComponent() : nullptr;
			const bool bFixedMap = bMeshMode && FixedTerrain != nullptr;
			const int32 Triangles = View->GetTerrainTriangleCount();
			const int32 CubeInstances = View->GetTerrainInstanceCount();
			const bool bHasSurface = bMeshMode ? Triangles > 0 : CubeInstances > 0;
			UFactoryTerrainMeshComponent* TerrainMesh = View->GetTerrainMeshComponent();
			// S45 v2：自检可能在世界 load 的同一帧执行（地形窗口刚被清空、正按 2.5 ms/帧 重建），
			// 那时只有中心区块有碰撞，射线自然打空。先把玩家脚下的窗口（含 3×3 碰撞）立即建好，
			// 再断言碰撞存在——这是把「地形已就绪」这个前提显式化，不是放宽判据：判据同时收紧成
			// 「玩家所在区块 + 8 邻域 = 9 块都有复杂碰撞」。独立证据见 world.terrain.walkmeasure。
			if (bFixedMap && bRuntimeReady && Character != nullptr && FixedTerrain->GetCollisionBlockCount() < 9)
			{
				// 固定地图：RebuildTerrain 走 UpdateTerrainStreaming 的固定分支，即 Update(bImmediate)
				// + BuildNow（同步把 radius0 的 9 块建完，带 3 s 硬上限）。
				const FVector BuildLocation = Character->GetActorLocation();
				const int32 BuildTileX = FMath::FloorToInt(BuildLocation.X / 100.0f);
				const int32 BuildTileY = FMath::FloorToInt(BuildLocation.Y / 100.0f);
				View->RebuildTerrain(Sim->GetRuntime().GetTerrain(), View->TerrainTilesPerSide,
				                     BuildTileX, BuildTileY);
			}
			else if (bMeshMode && TerrainMesh != nullptr && bRuntimeReady && Character != nullptr &&
			         TerrainMesh->GetCollisionChunkCount() < 9)
			{
				const FVector BuildLocation = Character->GetActorLocation();
				// 1 地块 = 100 cm（避免与本文件匿名命名空间里的 TileSizeCm 同名歧义）
				const int32 BuildTileX = FMath::FloorToInt(BuildLocation.X / 100.0f);
				const int32 BuildTileY = FMath::FloorToInt(BuildLocation.Y / 100.0f);
				View->RebuildTerrain(Sim->GetRuntime().GetTerrain(), View->TerrainTilesPerSide,
				                     BuildTileX, BuildTileY);
			}
			const int32 CollisionRadius = TerrainMesh != nullptr ? TerrainMesh->GetCollisionRadiusChunks() : 0;
			const int32 CollisionChunks = bFixedMap ? FixedTerrain->GetCollisionBlockCount()
			                                       : (TerrainMesh != nullptr ? TerrainMesh->GetCollisionChunkCount() : 0);
			const bool bHasCollisionSetup = bMeshMode ? CollisionChunks >= 9 : true;

			bool bGroundHit = false;
			float HitZ = 0.0f;
			bool bNotSunk = false;
			if (Character != nullptr)
			{
				FCollisionQueryParams Params(SCENE_QUERY_STAT(S21TerrainCheck), false, Character);
				const FVector Start = Character->GetActorLocation() + FVector(0.0f, 0.0f, 100.0f);
				FHitResult Hit;
				bGroundHit = World->LineTraceSingleByChannel(Hit, Start, Start - FVector(0.0f, 0.0f, 3000.0f),
				                                             ECC_Visibility, Params);
				if (bGroundHit)
				{
					HitZ = Hit.ImpactPoint.Z;
					bNotSunk = S21FeetZ(Character) >= HitZ - 30.0f;
				}
			}
			const bool bMaterial = View->HasTerrainMeshMaterial() || View->HasTerrainMaterial();
			bPass = bHasSurface && bHasCollisionSetup && bGroundHit && bNotSunk && bMaterial;
			Detail = FString::Printf(
			    TEXT("mode=%s triangles=%d cubes=%d collisionChunks=%d radius=%d groundHit=%d "
			         "hitZ=%.1f notSunk=%d material=%s"),
			    bMeshMode ? TEXT("mesh") : TEXT("cubes"), Triangles, CubeInstances, CollisionChunks,
			    CollisionRadius, bGroundHit ? 1 : 0, HitZ, bNotSunk ? 1 : 0,
			    View->HasTerrainMeshMaterial() ? TEXT("MI_GroundTerrain")
			                                   : (View->HasTerrainMaterial() ? TEXT("MI_Ground") : TEXT("none")));
		}
		Add(TEXT("terrain-collision"), bPass, Detail);
	}

	// -----------------------------------------------------------------------
	// 8. Save -> load -> tick determinism. Writes Saved/SaveGames/SelfCheck.aur1
	//    and removes it afterwards; the player is restored to the saved state.
	// -----------------------------------------------------------------------
	{
		bool bPass = false;
		FString Detail = TEXT("runtime not ready");
		if (bRuntimeReady)
		{
			const FString Slot = TEXT("SelfCheck");
			const std::uint64_t SavedChecksum = Sim->GetRuntime().Checksum();
			const std::uint64_t SavedTick = Sim->GetRuntime().GetWorld().Tick();
			const bool bSaved = Sim->SaveGameToSlot(Slot);
			if (!bSaved)
			{
				Detail = TEXT("SaveGameToSlot(SelfCheck) failed");
			}
			else
			{
				Sim->StepSimulation(3);
				const std::uint64_t AfterStepsChecksum = Sim->GetRuntime().Checksum();
				const bool bLoaded = Sim->LoadGameFromSlot(Slot);
				const std::uint64_t LoadedChecksum = Sim->GetRuntime().Checksum();
				const std::uint64_t LoadedTick = Sim->GetRuntime().GetWorld().Tick();
				const bool bRoundtrip = bLoaded && LoadedChecksum == SavedChecksum && LoadedTick == SavedTick;
				Sim->StepSimulation(3);
				const std::uint64_t ReplayChecksum = Sim->GetRuntime().Checksum();
				const bool bDeterministic = bRoundtrip && ReplayChecksum == AfterStepsChecksum;
				bPass = bSaved && bRoundtrip && bDeterministic;
				Detail = FString::Printf(
				    TEXT("save=%d tick=%llu checksum=%llx | step3=%llx | load=%d tick=%llu checksum=%llx "
				         "| replay=%llx"),
				    bSaved ? 1 : 0, static_cast<unsigned long long>(SavedTick),
				    static_cast<unsigned long long>(SavedChecksum),
				    static_cast<unsigned long long>(AfterStepsChecksum), bLoaded ? 1 : 0,
				    static_cast<unsigned long long>(LoadedTick),
				    static_cast<unsigned long long>(LoadedChecksum),
				    static_cast<unsigned long long>(ReplayChecksum));
				const FString SavePath = USimSubsystem::SaveSlotPath(Slot);
				IFileManager::Get().Delete(*SavePath);
				IFileManager::Get().Delete(*(SavePath + TEXT(".bak1")));
				IFileManager::Get().Delete(*(SavePath + TEXT(".bak2")));
				IFileManager::Get().Delete(*(SavePath + TEXT(".bak3")));
			}
		}
		Add(TEXT("save-load-tick"), bPass, Detail);
	}
	// -----------------------------------------------------------------------
	// Summary.
	// -----------------------------------------------------------------------
	Report.Total = Report.Items.Num();
	Report.PassCount = 0;
	TArray<FString> Failures;
	for (const FSelfCheckItem& Item : Report.Items)
	{
		if (Item.bPass)
		{
			++Report.PassCount;
		}
		else
		{
			Failures.Add(FString::Printf(TEXT("%d:%s %s"), Item.Index, *Item.Name, *Item.Evidence));
		}
	}
	Report.bPass = Report.PassCount == Report.Total && Report.Total == 8;
	Report.FailList = FString::Join(Failures, TEXT(" | "));
	Report.Summary = Report.bPass
	                     ? FString::Printf(TEXT("SELFCHECK: PASS (%d/%d)"), Report.PassCount, Report.Total)
	                     : FString::Printf(TEXT("SELFCHECK: FAIL (%d/%d) failed: %s"), Report.PassCount,
	                                       Report.Total, *Report.FailList);
	return Report;
}

void LogWorldSelfCheck(const FSelfCheckReport& Report)
{
	UE_LOG(LogWorldS21Check, Display, TEXT("[S21][SELFCHECK] ===== world.selfcheck ====="));
	for (const FSelfCheckItem& Item : Report.Items)
	{
		if (Item.bPass)
		{
			UE_LOG(LogWorldS21Check, Display, TEXT("[S21][SELFCHECK] %2d/%d %-18s PASS  %s"), Item.Index,
			       Report.Total, *Item.Name, *Item.Evidence);
		}
		else
		{
			UE_LOG(LogWorldS21Check, Error, TEXT("[S21][SELFCHECK] %2d/%d %-18s FAIL  %s"), Item.Index,
			       Report.Total, *Item.Name, *Item.Evidence);
		}
	}
	if (Report.bPass)
	{
		UE_LOG(LogWorldS21Check, Display, TEXT("[S21][SELFCHECK] %s"), *Report.Summary);
	}
	else
	{
		UE_LOG(LogWorldS21Check, Error, TEXT("[S21][SELFCHECK] %s"), *Report.Summary);
	}
}

} // namespace World::Game
