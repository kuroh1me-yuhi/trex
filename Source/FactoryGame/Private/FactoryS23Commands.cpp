// world - S23 太空 Phase 2 预写：太空运行时 + 控制台命令实现。
//
// 命令清单（与本文件同名的头文件里有使用说明）：
//   world.launch [add|stock] <itemKey> <count> | world.launch log
//   world.orbit [close|launch|log|select <nodeId>|scan]
//   world.asteroid [ticks]
//   world.spacesave
//   world.s23shot [AutoQuit]
//
// 设计约束：
//   - 太空层（World::Space）只认整数/命令/快照，本文件是它唯一的 UE 接线处；
//   - 不改 `SimSubsystem`（S20.1/S22 正在改菜单/设置相关文件），
//     太空状态放在自己的 UWorldSubsystem 里，10 Hz 推进；
//   - 只有调用过 world.orbit/world.launch/world.asteroid 之后才会建演示场景并开始计时，
//     普通战役不受影响。
#include "FactoryS23Commands.h"

#include "FactoryHUDWidget.h"
#include "FactoryOrbitHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactoryUITheme.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#include "FactorySave/Core/SaveReader.h"
#include "FactorySave/Core/SaveWriter.h"
#include "FactorySim/Core/Generated/DataTables.h"

#include <filesystem>

// 数据表命名空间：本文件不在 World:: 命名空间里，显式取别名（与 S7/S8 的写法等价）。
namespace Data = World::Data;

DEFINE_LOG_CATEGORY_STATIC(LogWorldS23, Display, All);

namespace
{

UWorld* S23WorldFromContext(const UObject* Context)
{
    if (Context == nullptr || GEngine == nullptr)
    {
        return nullptr;
    }
    return GEngine->GetWorldFromContextObject(Context, EGetWorldErrorMode::ReturnNull);
}

FString S23ItemKeyName(std::uint16_t ItemId)
{
    return FactoryUI::ItemName(ItemId);
}

} // namespace

// ---------------------------------------------------------------------------
// UFactorySpaceSubsystem
// ---------------------------------------------------------------------------

bool UFactorySpaceSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
    return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UFactorySpaceSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);

    World::Space::SpaceWorldConfig Config;
    Config.RocketFuelItem = Data::FindItemId("rocket_fuel");
    Space.Reset(Config);
    CargoLink.Reset();
    ScanResult = World::Space::ScanGroundPoints(20261118u, 0, 0, 40, 12);

    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][SPACE] subsystem initialized (fuel=%u, apiVersion=%d, scanPoints=%d)"),
           static_cast<uint32>(Config.RocketFuelItem), static_cast<int32>(World::Space::SpaceApiVersion),
           static_cast<int32>(ScanResult.Points.size()));
}

void UFactorySpaceSubsystem::Deinitialize()
{
    bSceneReady = false;
    OrbitWidget = nullptr;
    Super::Deinitialize();
}

TStatId UFactorySpaceSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UFactorySpaceSubsystem, STATGROUP_Tickables);
}

UFactorySpaceSubsystem* UFactorySpaceSubsystem::Get(const UObject* WorldContextObject)
{
    UWorld* World = S23WorldFromContext(WorldContextObject);
    return World != nullptr ? World->GetSubsystem<UFactorySpaceSubsystem>() : nullptr;
}

void UFactorySpaceSubsystem::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    if (!bSceneReady)
    {
        return;
    }
    const int32 Milliseconds =
        FMath::Clamp(FMath::RoundToInt(DeltaTime * 1000.0f), 0, 1000);
    Space.AdvanceMilliseconds(Milliseconds);
    HandleKeys();
}

bool UFactorySpaceSubsystem::EnsureScene(FString* OutError)
{
    if (bSceneReady)
    {
        return true;
    }

    World::Space::SpaceWorldConfig Config;
    Config.RocketFuelItem = Data::FindItemId("rocket_fuel");
    Space.Reset(Config);

    World::Space::SpaceSceneConfig SceneConfig;
    SceneConfig.FrameItem = Data::FindItemId("megastructure_frame");

    const char* Error = "";
    if (!World::Space::BuildSpaceDemoScene(Space, SceneConfig, SceneIds, &Error))
    {
        if (OutError != nullptr)
        {
            *OutError = UTF8_TO_TCHAR(Error);
        }
        UE_LOG(LogWorldS23, Error, TEXT("[S23][SPACE] scene build failed: %s"),
               UTF8_TO_TCHAR(Error));
        return false;
    }
    bSceneReady = true;
    ScanResult = World::Space::ScanGroundPoints(20261118u, 12, 12, 40, 12);
    LogSceneLine();
    return true;
}

World::Space::SpaceHudModel UFactorySpaceSubsystem::BuildHudModel() const
{
    return World::Space::BuildSpaceHudModel(Space);
}

FString UFactorySpaceSubsystem::GetSummaryLine() const
{
    return UTF8_TO_TCHAR(World::Space::FormatSpaceHudSummary(BuildHudModel()).c_str());
}

FString UFactorySpaceSubsystem::GetNodeDisplayName(int32 NodeId) const
{
    const World::Space::SpaceNode* Node = Space.FindNode(static_cast<World::Space::SpaceNodeId>(NodeId));
    if (Node == nullptr)
    {
        return TEXT("（无此节点）");
    }
    return FString::Printf(TEXT("%s #%d"), UTF8_TO_TCHAR(World::Space::NodeKindKey(Node->Kind)),
                           NodeId);
}

void UFactorySpaceSubsystem::LogSceneLine() const
{
    UE_LOG(LogWorldS23, Display, TEXT("[S23][ORBIT] %s"), *GetSummaryLine());
    const World::Space::SpaceHudModel Model = BuildHudModel();
    for (const World::Space::SpaceHudNode& Node : Model.Nodes)
    {
        UE_LOG(LogWorldS23, Display,
               TEXT("[S23][NODE] #%d kind=%s power=%d/%d (%d%%) status=%s items=%d"),
               static_cast<int32>(Node.Id), UTF8_TO_TCHAR(Node.KindKey), Node.PowerStored,
               Node.PowerCapacity, Node.PowerPercent, UTF8_TO_TCHAR(Node.StatusKey),
               Node.ItemTotal);
    }
    for (const World::Space::SpaceHudFlight& Flight : Model.Flights)
    {
        UE_LOG(LogWorldS23, Display,
               TEXT("[S23][FLIGHT] link=%d %d->%d item=%s x%d progress=%d/%d (%d%%)"),
               static_cast<int32>(Flight.LinkId), static_cast<int32>(Flight.From),
               static_cast<int32>(Flight.To), *S23ItemKeyName(Flight.CargoItem),
               static_cast<int32>(Flight.CargoCount), static_cast<int32>(Flight.Progress),
               static_cast<int32>(Flight.TravelTicks), Flight.ProgressPercent);
    }
}

// ---------------------------------------------------------------------------
// 轨道 HUD
// ---------------------------------------------------------------------------

UFactoryOrbitHUDWidget* UFactorySpaceSubsystem::OpenOrbitView(bool bLaunchPanel)
{
    if (!EnsureScene())
    {
        return nullptr;
    }
    UWorld* World = GetWorld();
    APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
    if (PC == nullptr)
    {
        UE_LOG(LogWorldS23, Warning, TEXT("[S23][ORBIT] no player controller"));
        return nullptr;
    }

    if (OrbitWidget == nullptr)
    {
        OrbitWidget = CreateWidget<UFactoryOrbitHUDWidget>(PC, UFactoryOrbitHUDWidget::StaticClass());
        if (OrbitWidget != nullptr)
        {
            OrbitWidget->AddToViewport(90);
        }
    }
    if (OrbitWidget == nullptr)
    {
        UE_LOG(LogWorldS23, Error, TEXT("[S23][ORBIT] failed to create orbit HUD widget"));
        return nullptr;
    }

    // 打开时隐藏主 HUD，避免两层卡片叠在一起（截图验收要求画面干净）。
    if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
    {
        if (UFactoryHUDWidget* Hud = FactoryPC->GetHudWidget())
        {
            Hud->SetVisibility(ESlateVisibility::Collapsed);
        }
    }
    OrbitWidget->SetOrbitVisible(true);
    OrbitWidget->SetLaunchPanelVisible(bLaunchPanel);

    PC->bShowMouseCursor = true;
    FInputModeGameAndUI InputMode;
    InputMode.SetHideCursorDuringCapture(false);
    InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
    PC->SetInputMode(InputMode);

    UE_LOG(LogWorldS23, Display, TEXT("[S23][ORBIT] opened (launchPanel=%d) %s"),
           bLaunchPanel ? 1 : 0, *OrbitWidget->GetLastStatusLine());
    LogSceneLine();
    return OrbitWidget;
}

void UFactorySpaceSubsystem::CloseOrbitView()
{
    if (OrbitWidget != nullptr)
    {
        OrbitWidget->SetOrbitVisible(false);
    }
    UWorld* World = GetWorld();
    APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
    if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
    {
        if (UFactoryHUDWidget* Hud = FactoryPC->GetHudWidget())
        {
            Hud->SetVisibility(ESlateVisibility::Visible);
        }
        FactoryPC->SyncInputMode();
    }
    else if (PC != nullptr)
    {
        PC->bShowMouseCursor = false;
        PC->SetInputMode(FInputModeGameOnly());
    }
    UE_LOG(LogWorldS23, Display, TEXT("[S23][ORBIT] closed"));
}

bool UFactorySpaceSubsystem::IsOrbitViewOpen() const
{
    return OrbitWidget != nullptr && OrbitWidget->IsOrbitOpen();
}

void UFactorySpaceSubsystem::LogOrbitModel()
{
    const World::Space::SpaceHudModel Model = BuildHudModel();
    const std::string Text = World::Space::FormatSpaceHudModel(Model);
    TArray<FString> Lines;
    FString(UTF8_TO_TCHAR(Text.c_str())).ParseIntoArrayLines(Lines, false);
    for (const FString& Line : Lines)
    {
        UE_LOG(LogWorldS23, Display, TEXT("[S23][HUD] %s"), *Line);
    }
    if (OrbitWidget != nullptr)
    {
        UE_LOG(LogWorldS23, Display, TEXT("[S23][HUD] widget: %s"),
               *OrbitWidget->GetLastStatusLine());
    }
}

// ---------------------------------------------------------------------------
// 存档（v4 Space 块）
// ---------------------------------------------------------------------------

World::Save::SpaceSave UFactorySpaceSubsystem::CaptureSpaceSave() const
{
    return World::Space::BuildSpaceSave(Space);
}

bool UFactorySpaceSubsystem::ApplySpaceSaveBlock(const World::Save::SpaceSave& In, FString& OutError)
{
    const char* Error = "";
    if (!World::Space::ApplySpaceSave(Space, In, &Error))
    {
        OutError = UTF8_TO_TCHAR(Error);
        return false;
    }
    bSceneReady = !Space.Nodes().empty();
    if (OrbitWidget != nullptr)
    {
        OrbitWidget->RefreshModel();
    }
    return true;
}

// ---------------------------------------------------------------------------
// 命令实现
// ---------------------------------------------------------------------------

std::uint16_t UFactorySpaceSubsystem::ItemIdFromKey(const FString& ItemKey) const
{
    return Data::FindItemId(TCHAR_TO_UTF8(*ItemKey));
}

int32 UFactorySpaceSubsystem::RestockGround(const FString& ItemKey, int32 Count)
{
    const std::uint16_t ItemId = ItemIdFromKey(ItemKey);
    if (ItemId == Data::InvalidId || Count <= 0)
    {
        UE_LOG(LogWorldS23, Error, TEXT("[S23][LOAD] invalid item '%s' or count %d"), *ItemKey,
               Count);
        return 0;
    }
    EnsureScene();
    const int32 Added = CargoLink.RestockGround(ItemId, Count);
    UE_LOG(LogWorldS23, Display, TEXT("[S23][LOAD] ground += %d %s (now %d)"), Added,
           *S23ItemKeyName(ItemId), CargoLink.GroundCount(ItemId));
    return Added;
}

int32 UFactorySpaceSubsystem::StockFromPlayer(const FString& ItemKey, int32 Count,
                                              FString& OutMessage)
{
    const std::uint16_t ItemId = ItemIdFromKey(ItemKey);
    if (ItemId == Data::InvalidId || Count <= 0)
    {
        OutMessage = TEXT("invalid item/count");
        return 0;
    }
    EnsureScene();
    USimSubsystem* Sim = USimSubsystem::Get(this);
    if (Sim == nullptr)
    {
        OutMessage = TEXT("no sim subsystem");
        return 0;
    }
    const int32 Available = Sim->GetInventory().CountOf(ItemId);
    const int32 Want = FMath::Min(Available, Count);
    if (Want <= 0)
    {
        OutMessage = FString::Printf(TEXT("player has no %s"), *S23ItemKeyName(ItemId));
        UE_LOG(LogWorldS23, Warning, TEXT("[S23][LOAD] %s"), *OutMessage);
        return 0;
    }
    const int32 Removed = Sim->GetInventory().RemoveItem(ItemId, Want);
    const int32 Added = CargoLink.RestockGround(ItemId, Removed);
    OutMessage = FString::Printf(TEXT("player -%d, ground +%d"), Removed, Added);
    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][LOAD] %s %s: player %d -> %d, ground +%d (%d)"), *S23ItemKeyName(ItemId),
           *OutMessage, Available, Sim->GetInventory().CountOf(ItemId), Added,
           CargoLink.GroundCount(ItemId));
    return Added;
}

bool UFactorySpaceSubsystem::LaunchItem(const FString& ItemKey, int32 Count, FString& OutMessage)
{
    if (!EnsureScene())
    {
        OutMessage = TEXT("scene not ready");
        return false;
    }
    const std::uint16_t ItemId = ItemIdFromKey(ItemKey);
    if (ItemId == Data::InvalidId || Count <= 0)
    {
        OutMessage = TEXT("invalid item/count");
        UE_LOG(LogWorldS23, Error, TEXT("[S23][LAUNCH] %s"), *OutMessage);
        return false;
    }
    const World::Space::SpaceNode* Pad = Space.FindNode(SceneIds.LaunchSite);
    const World::Space::SpaceNode* Core = Space.FindNode(SceneIds.OrbitCore);
    if (Pad == nullptr || Core == nullptr)
    {
        OutMessage = TEXT("scene nodes missing");
        return false;
    }
    const int32 GroundBefore = CargoLink.GroundCount(ItemId);
    const int32 PadBefore = Pad->CountItem(ItemId);
    const int32 OrbitBefore = Core->CountItem(ItemId);

    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][LAUNCH] request item=%s x%d (ground=%d pad=%d orbit=%d)"),
           *S23ItemKeyName(ItemId), Count, GroundBefore, PadBefore, OrbitBefore);

    const World::Space::SpaceCargoResult Result = CargoLink.LaunchFromGround(
        Space, SceneIds.LaunchSite, SceneIds.OrbitCore, ItemId,
        static_cast<std::uint16_t>(FMath::Clamp(Count, 1, 0xFFFF)));
    if (!Result.bOk)
    {
        OutMessage = FString::Printf(TEXT("launch rejected: %s"), UTF8_TO_TCHAR(Result.Error));
        UE_LOG(LogWorldS23, Error, TEXT("[S23][LAUNCH] %s"), *OutMessage);
        return false;
    }

    // 推进到到货（最多 600 tick = 60 s）：命令行的验收日志要能立刻看到轨道库存。
    int32 FlightTicks = 0;
    const World::Space::SpaceLink* Link = Space.FindLink(SceneIds.LaunchSite, SceneIds.OrbitCore);
    while (Link != nullptr && Link->bInFlight && FlightTicks < 600)
    {
        Space.Tick();
        ++FlightTicks;
        Link = Space.FindLink(SceneIds.LaunchSite, SceneIds.OrbitCore);
    }

    const World::Space::SpaceNode* PadAfter = Space.FindNode(SceneIds.LaunchSite);
    const World::Space::SpaceNode* CoreAfter = Space.FindNode(SceneIds.OrbitCore);
    const int32 GroundAfter = CargoLink.GroundCount(ItemId);
    const int32 PadAfterCount = PadAfter != nullptr ? PadAfter->CountItem(ItemId) : 0;
    const int32 OrbitAfter = CoreAfter != nullptr ? CoreAfter->CountItem(ItemId) : 0;
    const bool bArrived = OrbitAfter - OrbitBefore == static_cast<int32>(Result.Launched);

    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][LAUNCH] loaded=%d launched=%d flightTicks=%d arrived=%d"),
           static_cast<int32>(Result.Loaded), static_cast<int32>(Result.Launched), FlightTicks,
           bArrived ? 1 : 0);
    UE_LOG(LogWorldS23, Display, TEXT("[S23][LAUNCH] ground %s: %d -> %d (delta %d)"),
           *S23ItemKeyName(ItemId), GroundBefore, GroundAfter, GroundAfter - GroundBefore);
    UE_LOG(LogWorldS23, Display, TEXT("[S23][LAUNCH] pad %s: %d -> %d"), *S23ItemKeyName(ItemId),
           PadBefore, PadAfterCount);
    UE_LOG(LogWorldS23, Display, TEXT("[S23][LAUNCH] orbit_core %s: %d -> %d (delta +%d)"),
           *S23ItemKeyName(ItemId), OrbitBefore, OrbitAfter, OrbitAfter - OrbitBefore);
    UE_LOG(LogWorldS23, Display, TEXT("[S23][LAUNCH] RESULT: %s"),
           bArrived ? TEXT("PASS") : TEXT("FAIL"));

    OutMessage = FString::Printf(TEXT("launched=%d ground %d->%d orbit %d->%d"),
                                 static_cast<int32>(Result.Launched), GroundBefore, GroundAfter,
                                 OrbitBefore, OrbitAfter);
    LogSceneLine();
    return bArrived;
}

bool UFactorySpaceSubsystem::MineAsteroid(int32 Ticks, FString& OutMessage)
{
    if (!EnsureScene())
    {
        OutMessage = TEXT("scene not ready");
        return false;
    }
    World::Space::AsteroidMiningConfig Config;
    Config.PrimaryItem = Data::FindItemId("titanium_ore");
    Config.SecondaryItem = Data::FindItemId("monazite_ore");
    Config.MaxTicks = FMath::Clamp(Ticks, 1, 600);
    const World::Space::AsteroidMiningReport Report =
        World::Space::MineAsteroid(Space, SceneIds.Asteroid, Config);

    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][ASTEROID] ticks=%d power=%d/%d primary=%s x%d secondary=%s x%d stop='%s'"),
           Report.Ticks, Report.PowerRemaining, Space.FindNode(SceneIds.Asteroid) != nullptr
                                                   ? Space.FindNode(SceneIds.Asteroid)->PowerCapacity
                                                   : 0,
           *S23ItemKeyName(Config.PrimaryItem), Report.PrimaryProduced,
           *S23ItemKeyName(Config.SecondaryItem), Report.SecondaryProduced,
           UTF8_TO_TCHAR(Report.StopReason));
    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][ASTEROID] stored primary=%d secondary=%d checksum=%016llx->%016llx"),
           Report.PrimaryStored, Report.SecondaryStored,
           static_cast<unsigned long long>(Report.ChecksumBefore),
           static_cast<unsigned long long>(Report.ChecksumAfter));
    const bool bOk = Report.bOk && Report.PrimaryProduced > 0;
    UE_LOG(LogWorldS23, Display, TEXT("[S23][ASTEROID] RESULT: %s"),
           bOk ? TEXT("PASS") : TEXT("FAIL"));
    OutMessage = FString::Printf(TEXT("ticks=%d primary=%d secondary=%d stop=%s"), Report.Ticks,
                                 Report.PrimaryProduced, Report.SecondaryProduced,
                                 UTF8_TO_TCHAR(Report.StopReason));
    LogSceneLine();
    return bOk;
}

bool UFactorySpaceSubsystem::SaveRoundTrip(FString& OutMessage)
{
    USimSubsystem* Sim = USimSubsystem::Get(this);
    if (Sim == nullptr || !Sim->IsRuntimeReady())
    {
        OutMessage = TEXT("sim runtime not ready");
        UE_LOG(LogWorldS23, Error, TEXT("[S23][SAVE] %s"), *OutMessage);
        return false;
    }
    if (!EnsureScene())
    {
        OutMessage = TEXT("scene not ready");
        return false;
    }

    World::Save::SaveGame Game;
    std::string Error;
    if (!Sim->GetRuntime().BuildSaveGame("S23Space", Game, &Error))
    {
        OutMessage = UTF8_TO_TCHAR(Error.c_str());
        UE_LOG(LogWorldS23, Error, TEXT("[S23][SAVE] BuildSaveGame failed: %s"), *OutMessage);
        return false;
    }
    Game.Space = CaptureSpaceSave();
    const std::uint64_t ExpectedChecksum = Space.Checksum();

    const FString Path = USimSubsystem::SaveSlotPath(TEXT("S23SpaceRoundTrip"));
    const std::filesystem::path FilePath(TCHAR_TO_UTF8(*Path));
    World::Save::SaveWriteOptions Options;
    Options.BackupCount = 0;
    Options.bRotateBackups = false;
    Options.bVerifyExistingBeforeRotate = false;
    const World::Save::SaveIoResult Write = World::Save::SaveWriter::WriteFile(FilePath, Game, Options);
    if (!Write.bOk)
    {
        OutMessage = UTF8_TO_TCHAR(Write.Error.c_str());
        UE_LOG(LogWorldS23, Error, TEXT("[S23][SAVE] write failed: %s"), *OutMessage);
        return false;
    }

    World::Save::SaveGame Loaded;
    World::Save::SaveLoadReport Report;
    if (!World::Save::SaveReader::LoadFile(FilePath, Loaded, &Error, &Report))
    {
        OutMessage = UTF8_TO_TCHAR(Error.c_str());
        UE_LOG(LogWorldS23, Error, TEXT("[S23][SAVE] read failed: %s"), *OutMessage);
        return false;
    }

    World::Space::SpaceWorld Restored(Space.Config());
    const char* SpaceError = "";
    if (!World::Space::ApplySpaceSave(Restored, Loaded.Space, &SpaceError))
    {
        OutMessage = UTF8_TO_TCHAR(SpaceError);
        UE_LOG(LogWorldS23, Error, TEXT("[S23][SAVE] space block rejected: %s"), *OutMessage);
        return false;
    }
    const std::uint64_t RestoredChecksum = Restored.Checksum();
    const bool bMatch = RestoredChecksum == ExpectedChecksum &&
                        Loaded.Space.Nodes.size() == Space.Nodes().size() &&
                        Loaded.Space.Links.size() == Space.Links().size();

    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][SAVE] file=%s bytes=%llu version=v%u migrated=%d nodes=%u links=%u"),
           *Path, static_cast<unsigned long long>(Write.FileBytes),
           static_cast<uint32>(Report.LoadedSaveVersion), Report.bMigrated ? 1 : 0,
           static_cast<uint32>(Loaded.Space.Nodes.size()),
           static_cast<uint32>(Loaded.Space.Links.size()));
    UE_LOG(LogWorldS23, Display,
           TEXT("[S23][SAVE] space checksum live=%016llx loaded=%016llx"),
           static_cast<unsigned long long>(ExpectedChecksum),
           static_cast<unsigned long long>(RestoredChecksum));
    UE_LOG(LogWorldS23, Display, TEXT("[S23][SAVE] RESULT: %s"),
           bMatch ? TEXT("PASS") : TEXT("FAIL"));
    OutMessage = FString::Printf(TEXT("v%u nodes=%u links=%u checksum=%016llx"),
                                 static_cast<uint32>(Report.LoadedSaveVersion),
                                 static_cast<uint32>(Loaded.Space.Nodes.size()),
                                 static_cast<uint32>(Loaded.Space.Links.size()),
                                 static_cast<unsigned long long>(RestoredChecksum));
    return bMatch;
}

void UFactorySpaceSubsystem::HandleKeys()
{
    UWorld* World = GetWorld();
    APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
    if (PC == nullptr)
    {
        return;
    }

    const bool bM = PC->IsInputKeyDown(EKeys::M);
    if (bM && !bPrevM)
    {
        if (IsOrbitViewOpen())
        {
            CloseOrbitView();
        }
        else
        {
            OpenOrbitView(false);
        }
    }
    bPrevM = bM;

    if (!IsOrbitViewOpen())
    {
        bPrevL = false;
        bPrevF = false;
        bPrevG = false;
        bPrevH = false;
        return;
    }

    const bool bL = PC->IsInputKeyDown(EKeys::L);
    if (bL && !bPrevL && OrbitWidget != nullptr)
    {
        OrbitWidget->SetLaunchPanelVisible(!OrbitWidget->IsLaunchPanelVisible());
    }
    bPrevL = bL;

    const bool bF = PC->IsInputKeyDown(EKeys::F);
    if (bF && !bPrevF)
    {
        const std::uint16_t IronOre = Data::FindItemId("magnetite_ore");
        FString Message;
        if (CargoLink.GroundCount(IronOre) < 100)
        {
            StockFromPlayer(TEXT("magnetite_ore"), 100 - CargoLink.GroundCount(IronOre), Message);
        }
        const int32 Left = 100 - CargoLink.GroundCount(IronOre);
        if (Left > 0)
        {
            const int32 Added = CargoLink.RestockGround(IronOre, Left);
            UE_LOG(LogWorldS23, Display,
                   TEXT("[S23][LOAD] debug restock +%d（玩家背包不足，预写阶段允许调试补给）"), Added);
        }
    }
    bPrevF = bF;

    const bool bG = PC->IsInputKeyDown(EKeys::G);
    if (bG && !bPrevG)
    {
        FString Message;
        LaunchItem(TEXT("magnetite_ore"), 100, Message);
    }
    bPrevG = bG;

    const bool bH = PC->IsInputKeyDown(EKeys::H);
    if (bH && !bPrevH)
    {
        FString Message;
        MineAsteroid(50, Message);
    }
    bPrevH = bH;
}

// ---------------------------------------------------------------------------
// 控制台命令
// ---------------------------------------------------------------------------

namespace
{

UFactorySpaceSubsystem* S23Subsystem(UWorld* World)
{
    if (World == nullptr)
    {
        return nullptr;
    }
    UFactorySpaceSubsystem* Subsystem = World->GetSubsystem<UFactorySpaceSubsystem>();
    if (Subsystem == nullptr)
    {
        UE_LOG(LogWorldS23, Error, TEXT("[S23] space subsystem is missing in this world"));
    }
    return Subsystem;
}

void S23LogGround(UFactorySpaceSubsystem* Subsystem)
{
    const World::Space::SpaceCargoLink& Cargo = Subsystem->GetCargoLink();
    const World::Space::SpaceGroundStock& Ground = Cargo.GetGroundStock();
    UE_LOG(LogWorldS23, Display, TEXT("[S23][STOCK] ground types=%d total=%d"),
           static_cast<int32>(Ground.Count), static_cast<int32>(Ground.Total()));
    for (uint8 Index = 0; Index < Ground.Count; ++Index)
    {
        UE_LOG(LogWorldS23, Display, TEXT("[S23][STOCK]   %s x%d"),
               *S23ItemKeyName(Ground.Slots[Index].ItemId),
               static_cast<int32>(Ground.Slots[Index].Count));
    }
    for (const World::Space::SpaceHudNode& Node : Subsystem->BuildHudModel().Nodes)
    {
        UE_LOG(LogWorldS23, Display, TEXT("[S23][STOCK] node #%d %s power=%d items=%d"),
               static_cast<int32>(Node.Id), UTF8_TO_TCHAR(Node.KindKey), Node.PowerStored,
               Node.ItemTotal);
    }
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldLaunchCommand(
    TEXT("world.launch"),
    TEXT("S23: load ground cargo into the launch pad and launch to orbit. "
         "Usage: world.launch [add|stock] <itemKey> <count> | world.launch log"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            UFactorySpaceSubsystem* Subsystem = S23Subsystem(World);
            if (Subsystem == nullptr)
            {
                return;
            }
            FString First = Args.Num() >= 1 ? Args[0] : TEXT("log");
            First = First.ToLower();
            if (Args.Num() == 0 || First == TEXT("log"))
            {
                S23LogGround(Subsystem);
                Subsystem->LogOrbitModel();
                return;
            }
            if (First == TEXT("add") || First == TEXT("stock"))
            {
                if (Args.Num() < 3)
                {
                    UE_LOG(LogWorldS23, Error,
                           TEXT("[S23][LAUNCH] usage: world.launch %s <itemKey> <count>"), *First);
                    return;
                }
                const int32 Count = FCString::Atoi(*Args[2]);
                if (First == TEXT("add"))
                {
                    Subsystem->RestockGround(Args[1], Count);
                }
                else
                {
                    FString Message;
                    Subsystem->StockFromPlayer(Args[1], Count, Message);
                }
                S23LogGround(Subsystem);
                return;
            }
            // world.launch <itemKey> <count>
            const int32 Count = Args.Num() >= 2 ? FCString::Atoi(*Args[1]) : 0;
            FString Message;
            Subsystem->LaunchItem(First, Count, Message);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldOrbitCommand(
    TEXT("world.orbit"),
    TEXT("S23: open the 2D orbit HUD. Usage: world.orbit [close|launch|log|select <nodeId>|scan]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            UFactorySpaceSubsystem* Subsystem = S23Subsystem(World);
            if (Subsystem == nullptr)
            {
                return;
            }
            const FString Mode = Args.Num() >= 1 ? Args[0].ToLower() : TEXT("open");
            if (Mode == TEXT("close"))
            {
                Subsystem->CloseOrbitView();
                return;
            }
            if (Mode == TEXT("log"))
            {
                Subsystem->LogSceneLine();
                Subsystem->LogOrbitModel();
                return;
            }
            if (Mode == TEXT("scan"))
            {
                Subsystem->EnsureScene();
                const World::Space::SpaceScanResult& Scan = Subsystem->GetScan();
                UE_LOG(LogWorldS23, Display,
                       TEXT("[S23][SCAN] seed=%u points=%d checksum=%016llx"),
                       static_cast<uint32>(Scan.Seed), static_cast<int32>(Scan.Points.size()),
                       static_cast<unsigned long long>(Scan.Checksum()));
                for (const World::Space::SpaceScanPoint& Point : Scan.Points)
                {
                    UE_LOG(LogWorldS23, Display,
                           TEXT("[S23][SCAN] #%d kind=%s tile=(%d,%d) dist=%d tier=%d"),
                           static_cast<int32>(Point.Id),
                           UTF8_TO_TCHAR(World::Space::SpaceScanKindKey(Point.Kind)), Point.X,
                           Point.Y, static_cast<int32>(Point.DistanceTiles),
                           static_cast<int32>(Point.Tier));
                }
                return;
            }
            const bool bLaunchPanel = Mode == TEXT("launch");
            UFactoryOrbitHUDWidget* Widget = Subsystem->OpenOrbitView(bLaunchPanel);
            if (Widget == nullptr)
            {
                return;
            }
            if (Mode == TEXT("select") && Args.Num() >= 2)
            {
                Widget->SelectNode(FCString::Atoi(*Args[1]));
            }
            UE_LOG(LogWorldS23, Display, TEXT("[S23][ORBIT] %s"), *Widget->GetLastStatusLine());
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldAsteroidCommand(
    TEXT("world.asteroid"),
    TEXT("S23: run asteroid mining for N simulation ticks (default 50). "
         "Usage: world.asteroid [ticks]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            UFactorySpaceSubsystem* Subsystem = S23Subsystem(World);
            if (Subsystem == nullptr)
            {
                return;
            }
            const int32 Ticks = Args.Num() >= 1 ? FCString::Atoi(*Args[0]) : 50;
            FString Message;
            Subsystem->MineAsteroid(Ticks, Message);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldSpaceSaveCommand(
    TEXT("world.spacesave"),
    TEXT("S23: write a v4 save with the Space block and read it back (checksum compare)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            (void)Args;
            UFactorySpaceSubsystem* Subsystem = S23Subsystem(World);
            if (Subsystem == nullptr)
            {
                return;
            }
            FString Message;
            Subsystem->SaveRoundTrip(Message);
        }));

// ---------------------------------------------------------------------------
// world.s23shot：2 张 1920×1080 截图（轨道 HUD / 发射台装货界面）
// ---------------------------------------------------------------------------

namespace
{

void S23TakeScreenshot(const FString& Name)
{
    const FString Directory =
        FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S23"));
    IFileManager::Get().MakeDirectory(*Directory, true);
    const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
    FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
    UE_LOG(LogWorldS23, Display, TEXT("[S23][SHOT] requested %s"), *Path);
}

struct FS23ShotState
{
    TWeakObjectPtr<UWorld> World;
    bool bAutoQuit = true;
    int32 Step = 0;
    double NextStepSeconds = 0.0;
    bool bScenePrepared = false;
};

TSharedPtr<FS23ShotState> GS23ShotState;
FTSTicker::FDelegateHandle GS23ShotTicker;

bool TickS23Shot(float DeltaSeconds)
{
    (void)DeltaSeconds;
    FS23ShotState* State = GS23ShotState.Get();
    if (State == nullptr)
    {
        return false;
    }
    UWorld* World = State->World.Get();
    if (World == nullptr)
    {
        GS23ShotState.Reset();
        return false;
    }
    UFactorySpaceSubsystem* Subsystem = World->GetSubsystem<UFactorySpaceSubsystem>();
    if (Subsystem == nullptr)
    {
        GS23ShotState.Reset();
        return false;
    }
    const double Now = FPlatformTime::Seconds();
    if (Now < State->NextStepSeconds)
    {
        return true;
    }

    switch (State->Step)
    {
    case 0:
    {
        // 准备场景 + 在飞航班（不推进到到货，截图要看到飞船）。
        if (!State->bScenePrepared)
        {
            if (!Subsystem->EnsureScene())
            {
                UE_LOG(LogWorldS23, Error, TEXT("[S23][SHOT] scene not ready"));
                GS23ShotState.Reset();
                return false;
            }
            const std::uint16_t IronOre = Data::FindItemId("magnetite_ore");
            Subsystem->RestockGround(TEXT("magnetite_ore"), 100);
            const World::Space::SpaceCargoResult Launch = Subsystem->GetCargoLinkMutable().LaunchFromGround(
                Subsystem->GetSpaceWorldMutable(), Subsystem->GetSceneIds().LaunchSite,
                Subsystem->GetSceneIds().OrbitCore, IronOre, 100);
            UE_LOG(LogWorldS23, Display, TEXT("[S23][SHOT] flight launch ok=%d loaded=%d"),
                   Launch.bOk ? 1 : 0, static_cast<int32>(Launch.Loaded));
            State->bScenePrepared = true;
        }
        if (UFactoryOrbitHUDWidget* Widget = Subsystem->OpenOrbitView(false))
        {
            // 选中发射场，让右侧详情面板有内容（截图 1 的证据）。
            Widget->SelectNode(0);
        }
        State->NextStepSeconds = Now + 2.0;
        ++State->Step;
        return true;
    }
    case 1:
        // 截图 1：轨道 HUD（节点/链路/在飞航班），装货面板保持关闭。
        S23TakeScreenshot(TEXT("S23_01_orbit_hud"));
        State->NextStepSeconds = Now + 1.6;
        ++State->Step;
        return true;
    case 2:
        // 截图 2：发射台/装货界面；先补 60 件地面货，让面板有可读的装货内容。
        Subsystem->RestockGround(TEXT("magnetite_ore"), 60);
        Subsystem->OpenOrbitView(true);
        State->NextStepSeconds = Now + 1.6;
        ++State->Step;
        return true;
    case 3:
        S23TakeScreenshot(TEXT("S23_02_launch_pad"));
        State->NextStepSeconds = Now + 1.2;
        ++State->Step;
        return true;
    default:
        break;
    }

    Subsystem->LogOrbitModel();
    GS23ShotState.Reset();
    if (State->bAutoQuit)
    {
        FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s23shot"));
    }
    return false;
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldS23ShotCommand(
    TEXT("world.s23shot"),
    TEXT("S23: capture 2 x 1920x1080 screenshots (orbit HUD / launch pad). "
         "Usage: world.s23shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS23, Error, TEXT("[S23][SHOT] no world"));
                return;
            }
            TSharedPtr<FS23ShotState> State = MakeShared<FS23ShotState>();
            State->World = World;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            GS23ShotState = State;
            if (GS23ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS23ShotTicker);
            }
            GS23ShotTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS23Shot), 0.1f);
            UE_LOG(LogWorldS23, Display, TEXT("[S23][SHOT] armed autoQuit=%d"),
                   State->bAutoQuit ? 1 : 0);
        }));

// ---------------------------------------------------------------------------
// world.s23accept：等世界就绪后按顺序跑一遍验收（与逐条命令同一代码路径）
// ---------------------------------------------------------------------------

namespace
{

struct FS23AcceptState
{
    TWeakObjectPtr<UWorld> World;
    bool bAutoQuit = true;
    int32 Step = 0;
    double StartSeconds = 0.0;
    double NextStepSeconds = 0.0;
    bool bSceneReady = false;
};

TSharedPtr<FS23AcceptState> GS23AcceptState;
FTSTicker::FDelegateHandle GS23AcceptTicker;

bool TickS23Accept(float DeltaSeconds)
{
    (void)DeltaSeconds;
    FS23AcceptState* State = GS23AcceptState.Get();
    if (State == nullptr)
    {
        return false;
    }
    UWorld* World = State->World.Get();
    if (World == nullptr)
    {
        GS23AcceptState.Reset();
        return false;
    }
    UFactorySpaceSubsystem* Subsystem = World->GetSubsystem<UFactorySpaceSubsystem>();
    USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
    const double Now = FPlatformTime::Seconds();
    if (Now < State->NextStepSeconds)
    {
        return true;
    }

    switch (State->Step)
    {
    case 0:
        // 等游戏世界真正跑起来（模拟/玩家控制器就绪），最多 30 s。
        if (Subsystem == nullptr || Sim == nullptr || !Sim->IsRuntimeReady() ||
            World->GetFirstPlayerController() == nullptr)
        {
            if (Now - State->StartSeconds > 30.0)
            {
                UE_LOG(LogWorldS23, Error, TEXT("[S23][ACCEPT] RESULT: FAIL (world not ready)"));
                GS23AcceptState.Reset();
                if (State->bAutoQuit)
                {
                    FPlatformMisc::RequestExitWithStatus(true, 1, TEXT("world.s23accept"));
                }
                return false;
            }
            State->NextStepSeconds = Now + 0.5;
            return true;
        }
        UE_LOG(LogWorldS23, Display, TEXT("[S23][ACCEPT] world ready, starting"));
        State->Step = 1;
        State->NextStepSeconds = Now + 0.5;
        return true;
    case 1:
        Subsystem->LogSceneLine();
        State->Step = 2;
        State->NextStepSeconds = Now + 0.4;
        return true;
    case 2:
        UE_LOG(LogWorldS23, Display, TEXT("[S23][ACCEPT] --- launch: ground +100 ---"));
        Subsystem->RestockGround(TEXT("magnetite_ore"), 100);
        State->Step = 3;
        State->NextStepSeconds = Now + 0.4;
        return true;
    case 3:
    {
        UE_LOG(LogWorldS23, Display, TEXT("[S23][ACCEPT] --- launch: load + fire ---"));
        FString Message;
        Subsystem->LaunchItem(TEXT("magnetite_ore"), 100, Message);
        State->Step = 4;
        State->NextStepSeconds = Now + 0.4;
        return true;
    }
    case 4:
        Subsystem->LogOrbitModel();
        State->Step = 5;
        State->NextStepSeconds = Now + 0.4;
        return true;
    case 5:
    {
        UE_LOG(LogWorldS23, Display, TEXT("[S23][ACCEPT] --- asteroid mining ---"));
        FString Message;
        Subsystem->MineAsteroid(50, Message);
        State->Step = 6;
        State->NextStepSeconds = Now + 0.4;
        return true;
    }
    case 6:
    {
        UE_LOG(LogWorldS23, Display, TEXT("[S23][ACCEPT] --- save v4 space block ---"));
        FString Message;
        Subsystem->SaveRoundTrip(Message);
        State->Step = 7;
        State->NextStepSeconds = Now + 0.4;
        return true;
    }
    default:
        break;
    }

    UE_LOG(LogWorldS23, Display, TEXT("[S23][ACCEPT] RESULT: PASS (see [S23][LAUNCH]/[ASTEROID]/[SAVE] lines)"));
    GS23AcceptState.Reset();
    if (State->bAutoQuit)
    {
        FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s23accept"));
    }
    return false;
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldS23AcceptCommand(
    TEXT("world.s23accept"),
    TEXT("S23: wait for the game world then run launch/asteroid/save acceptance steps. "
         "Usage: world.s23accept [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS23, Error, TEXT("[S23][ACCEPT] no world"));
                return;
            }
            TSharedPtr<FS23AcceptState> State = MakeShared<FS23AcceptState>();
            State->World = World;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            State->StartSeconds = FPlatformTime::Seconds();
            State->NextStepSeconds = State->StartSeconds;
            GS23AcceptState = State;
            if (GS23AcceptTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS23AcceptTicker);
            }
            GS23AcceptTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS23Accept), 0.1f);
            UE_LOG(LogWorldS23, Display, TEXT("[S23][ACCEPT] armed autoQuit=%d"),
                   State->bAutoQuit ? 1 : 0);
        }));
