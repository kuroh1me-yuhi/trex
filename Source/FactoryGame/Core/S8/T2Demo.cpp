// world - S12 T2 产线闭环演示实现（引擎无关）。
#include "FactoryGame/Core/S8/T2Demo.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace World::Game
{
namespace
{

namespace Sim = World::Sim;
namespace Data = World::Data;

constexpr std::int32_t T2LayoutMinX = 0;
constexpr std::int32_t T2LayoutMaxX = 20;
constexpr std::int32_t T2LayoutMinY = -4;
constexpr std::int32_t T2LayoutMaxY = 7;

// S13.3：传送带 → 管道（tier1 10/s）。产量/布局不变，只有物流模型与校验和变化；
// 控制实验（T2Demo legacy 模式）证明机器侧产出完全一致。
constexpr std::uint64_t ExpectedChecksum = 0xECD97D6C4339FE9Aull;
constexpr std::int32_t ExpectedPlates = 36;
constexpr std::int32_t ExpectedOverflowPlates = 12;
constexpr std::int32_t ExpectedMotors = 12;
constexpr std::int32_t ExpectedCircuits = 24;
constexpr std::int32_t ExpectedItemsProduced = 72;

bool RectIsLand(const WorldGen::TerrainGenerator& Terrain, std::int32_t MinX, std::int32_t MinY,
                std::int32_t MaxX, std::int32_t MaxY)
{
    for (std::int32_t Y = MinY; Y <= MaxY; ++Y)
    {
        for (std::int32_t X = MinX; X <= MaxX; ++X)
        {
            if (!WorldGen::IsLandBiome(Terrain.SampleBiomeWeights(X, Y).Dominant()))
            {
                return false;
            }
        }
    }
    return true;
}

bool FindLandOrigin(const WorldGen::TerrainGenerator& Terrain, std::int32_t& OutX,
                    std::int32_t& OutY, std::string& OutNote)
{
    // 从原点向外按 Chebyshev 环搜索一块能容纳完整布局的陆地；坐标只影响布局平移。
    for (std::int32_t Radius = 0; Radius <= 80; ++Radius)
    {
        for (std::int32_t Y = -Radius; Y <= Radius; ++Y)
        {
            for (std::int32_t X = -Radius; X <= Radius; ++X)
            {
                if (std::max(std::abs(X), std::abs(Y)) != Radius)
                {
                    continue;
                }
                if (RectIsLand(Terrain, X + T2LayoutMinX, Y + T2LayoutMinY, X + T2LayoutMaxX,
                               Y + T2LayoutMaxY))
                {
                    OutX = X;
                    OutY = Y;
                    OutNote = "origin found by land scan";
                    return true;
                }
            }
        }
    }

    OutX = 0;
    OutY = 0;
    OutNote = "no all-land rectangle found; using origin (0,0)";
    return false;
}

std::int32_t CountItemInChest(const Sim::Machine& Chest, std::uint16_t ItemId)
{
    std::int32_t Total = 0;
    for (std::uint8_t Index = 0; Index < Chest.StorageCount; ++Index)
    {
        if (Chest.Storage[Index].ItemId == ItemId)
        {
            Total += Chest.Storage[Index].Count;
        }
    }
    return Total;
}

std::int32_t CountChestItems(const Sim::Machine& Chest)
{
    std::int32_t Total = 0;
    for (std::uint8_t Index = 0; Index < Chest.StorageCount; ++Index)
    {
        Total += Chest.Storage[Index].Count;
    }
    return Total;
}

std::string SummaryLine(const FT2DemoReport& Report)
{
    char Buffer[512];
    std::snprintf(Buffer, sizeof(Buffer),
                  "origin=(%d,%d) tick=%d plates=%d overflow=%d motors=%d circuits=%d "
                  "itemsProduced=%d rejected=%d checksum=%llx",
                  Report.OriginX, Report.OriginY, Report.Ticks, Report.RefinedSteelPlates,
                  Report.OverflowSteelPlates, Report.ElectricMotors, Report.AdvancedCircuits,
                  Report.ItemsProduced, Report.BuildRejected,
                  static_cast<unsigned long long>(Report.Checksum));
    return std::string(Buffer);
}

} // namespace

FT2DemoReport RunT2Demo(Sim::SimWorld& World, const WorldGen::TerrainGenerator& Terrain,
                        FInventory& Inventory, FOreField& Ore, const FT2DemoConfig& Config)
{
    (void)Inventory;
    (void)Ore;

    FT2DemoReport Report;
    Report.bLegacyBelts = Config.bLegacyBelts;
    const std::int32_t MaxTicks = std::max<std::int32_t>(1, Config.MaxTicks);

    if (Config.bUseFixedOrigin)
    {
        Report.OriginX = Config.OriginX;
        Report.OriginY = Config.OriginY;
    }
    else
    {
        std::string Note;
        FindLandOrigin(Terrain, Report.OriginX, Report.OriginY, Note);
        Report.Log.push_back("layout: " + Note);
    }

    const auto X = [&Report](std::int32_t Offset) { return Report.OriginX + Offset; };
    const auto Y = [&Report](std::int32_t Offset) { return Report.OriginY + Offset; };
    const auto Def = [](const char* Key) { return Data::FindMachineId(Key); };
    const auto Rec = [](const char* Key) { return Data::FindRecipeId(Key); };
    const auto Item = [](const char* Key) { return Data::FindItemId(Key); };

    std::size_t Enqueued = 0;
    auto BuildMachine = [&](std::int32_t InX, std::int32_t InY, const char* Key,
                            std::uint8_t Rotation, const char* RecipeKey = nullptr)
    {
        const std::uint16_t RecipeId = RecipeKey != nullptr ? Rec(RecipeKey) : Data::InvalidId;
        World.Enqueue(Sim::SimCommand::BuildMachine(X(InX), Y(InY), Def(Key), Rotation, RecipeId));
        ++Enqueued;
    };
    // S13.3：产线物流全部改成管道（tier1 10 件/秒）；机械臂仍然 0.5 s/件，所以节拍不变。
    auto BuildPipe = [&](std::int32_t InX, std::int32_t InY, std::uint8_t Direction)
    {
        if (Config.bLegacyBelts)
        {
            World.Enqueue(Sim::SimCommand::BuildBelt(X(InX), Y(InY), 1, Direction));
        }
        else
        {
            World.Enqueue(Sim::SimCommand::BuildPipe(X(InX), Y(InY), Def("pipe_t1"), Direction));
        }
        ++Enqueued;
    };
    auto Feed = [&](std::int32_t InX, std::int32_t InY, const char* ItemKey, std::uint32_t Count)
    {
        World.Enqueue(Sim::SimCommand::InsertItems(X(InX), Y(InY), Item(ItemKey), Count));
        ++Enqueued;
    };

    // ---- 生产机器 ---------------------------------------------------------
    BuildMachine(0, 0, "refinery", 0, "refined_steel");
    BuildMachine(10, -4, "assembler_2", 0, "circuit_assembly");
    BuildMachine(10, 1, "assembler_2", 0, "motor_assembly");

    // ---- 分流器 / 合流器 ---------------------------------------------------
    Report.SplitterX = X(7);
    Report.SplitterY = Y(1);
    Report.MergerX = X(17);
    Report.MergerY = Y(2);
    BuildMachine(7, 1, "splitter", 1); // 朝东：输入西，出口东/南/北
    BuildMachine(17, 2, "merger", 1);  // 朝东：输入西/南/北，出口东

    // ---- 管道（S13.3 替代传送带） -----------------------------------------
    BuildPipe(5, 1, 1);
    BuildPipe(6, 1, 1); // 精炼厂出口 → 分流器
    BuildPipe(8, 1, 1); // 分流器前出口 → 电机组装
    BuildPipe(7, 0, 2);
    BuildPipe(7, -1, 2);
    BuildPipe(7, -2, 1);
    BuildPipe(8, -2, 1); // 分流器右出口 → 电路组装
    BuildPipe(7, 2, 0);
    BuildPipe(7, 3, 0); // 分流器左出口 → 侧箱（第三个出口）
    BuildPipe(15, 2, 1);
    BuildPipe(16, 2, 1); // 电机 → 合流器西输入
    BuildPipe(15, -3, 1);
    BuildPipe(16, -3, 1);
    BuildPipe(17, -3, 0);
    BuildPipe(17, -2, 0);
    BuildPipe(17, -1, 0);
    BuildPipe(17, 0, 0);
    BuildPipe(17, 1, 0); // 先进电路 → 合流器南输入
    BuildPipe(18, 2, 1); // 合流器出口 → 输出箱

    // ---- 机械臂 -----------------------------------------------------------
    BuildMachine(4, 1, "inserter", 1);  // 精炼厂 → 输出带
    BuildMachine(9, 1, "inserter", 1);  // 前出口带 → 电机组装输入
    BuildMachine(9, -2, "inserter", 1); // 右出口带 → 电路组装输入
    BuildMachine(7, 4, "inserter", 0);  // 左出口带 → 侧箱
    BuildMachine(14, 2, "inserter", 1); // 电机输出 → 输出带
    BuildMachine(14, -3, "inserter", 1); // 先进电路输出 → 输出带
    BuildMachine(19, 2, "inserter", 1); // 合流出口带 → 输出箱

    // ---- 箱子 -------------------------------------------------------------
    BuildMachine(7, 5, "chest", 0);
    BuildMachine(20, 2, "chest", 0);

    // ---- 供电：3 台发电机 + 3 根电线杆（间距 5，半径 6）------------------
    BuildMachine(4, 0, "power_pole", 0);
    BuildMachine(9, 0, "power_pole", 0);
    BuildMachine(14, 0, "power_pole", 0);
    BuildMachine(0, 6, "generator", 0);
    BuildMachine(4, 6, "generator", 0);
    BuildMachine(8, 6, "generator", 0);

    // ---- 固定喂料 ---------------------------------------------------------
    Feed(0, 0, "steel_ingot", 24);
    Feed(0, 0, "coal", 12);
    Feed(0, 6, "coal", 60);
    Feed(4, 6, "coal", 60);
    Feed(8, 6, "coal", 60);
    Feed(10, 1, "iron_gear", 100);
    Feed(10, 1, "copper_cable", 100);
    Feed(10, -4, "circuit_board", 100);
    Feed(10, -4, "rare_crystal", 100);

    // Build + feed 在同一个 Step 内应用：第 1 tick 就能看到完整电网/配方。
    World.Step();
    const std::vector<Sim::CommandResult>& Results = World.LastCommandResults();
    if (Results.size() != Enqueued)
    {
        Report.Error = "command result count mismatch";
    }
    for (const Sim::CommandResult& Result : Results)
    {
        if (!Result.bOk)
        {
            ++Report.BuildRejected;
            if (Report.Error.empty())
            {
                Report.Error = Result.Error != nullptr ? Result.Error : "command rejected";
            }
        }
    }

    Report.Ticks = 1;
    for (std::int32_t Tick = 1; Tick < MaxTicks && Report.BuildRejected == 0; ++Tick)
    {
        World.Step();
        Report.Ticks = Tick + 1;
    }

    // ---- 收集产物 ---------------------------------------------------------
    const Sim::Machine* OutputChest = World.FindMachineAt(X(20), Y(2));
    const Sim::Machine* OverflowChest = World.FindMachineAt(X(7), Y(5));
    if (OutputChest == nullptr || OverflowChest == nullptr)
    {
        Report.Error = "output/overflow chest missing";
        return Report;
    }

    Report.ElectricMotors = CountItemInChest(*OutputChest, Item("electric_motor"));
    Report.AdvancedCircuits = CountItemInChest(*OutputChest, Item("advanced_circuit"));
    Report.OverflowSteelPlates = CountItemInChest(*OverflowChest, Item("steel_plate"));
    Report.ItemsProduced = static_cast<std::int32_t>(World.GetStats().ItemsProduced);
    Report.RefinedSteelPlates =
        Report.ItemsProduced - Report.ElectricMotors - Report.AdvancedCircuits;
    Report.Checksum = World.Checksum();

    // 诊断行保留在 log 里：出问题时能直接看出是没电、没料还是没出件。
    auto AppendMachineDiag = [&](const char* Label, std::int32_t InX, std::int32_t InY)
    {
        char Buffer[256];
        const Sim::Machine* Entity = World.FindMachineAt(X(InX), Y(InY));
        if (Entity == nullptr)
        {
            std::snprintf(Buffer, sizeof(Buffer), "%s missing", Label);
        }
        else
        {
            std::snprintf(Buffer, sizeof(Buffer),
                          "%s status=%s supply=%u%% progress=%d/%d plates=%d motors=%d circuits=%d",
                          Label, Sim::MachineStatusKey(Entity->Status),
                          static_cast<unsigned>(Entity->SupplyPercent), Entity->Progress,
                          Entity->Duration, Entity->InputCountOf(Item("steel_plate")),
                          Entity->OutputCountOf(Item("electric_motor")),
                          Entity->OutputCountOf(Item("advanced_circuit")));
        }
        Report.Log.push_back(Buffer);
    };
    AppendMachineDiag("crafters: m1", 10, 1);
    AppendMachineDiag("crafters: m2", 10, -4);
    AppendMachineDiag("crafters: refinery", 0, 0);
    AppendMachineDiag("crafters: i3", 9, -2);
    AppendMachineDiag("crafters: i5", 14, -3);
    AppendMachineDiag("crafters: splitter", 7, 1);
    AppendMachineDiag("crafters: merger", 17, 2);

    // ---- 断言 -------------------------------------------------------------
    auto Fail = [&Report](const char* Text)
    {
        if (Report.Error.empty())
        {
            Report.Error = Text;
        }
    };
    if (Report.BuildRejected != 0)
    {
        Fail("some build/feed commands were rejected");
    }
    else if (Config.bVisualOnly)
    {
        Report.Log.push_back("VISUAL: stopped at configured tick for screenshot");
        Report.Log.push_back(SummaryLine(Report));
        Report.bOk = true;
        return Report;
    }
    if (Report.RefinedSteelPlates != ExpectedPlates)
    {
        Fail("refined steel plate count mismatch");
    }
    if (Report.OverflowSteelPlates != ExpectedOverflowPlates)
    {
        Fail("splitter third output count mismatch");
    }
    if (Report.ElectricMotors != ExpectedMotors)
    {
        Fail("electric motor count mismatch");
    }
    if (Report.AdvancedCircuits != ExpectedCircuits)
    {
        Fail("advanced circuit count mismatch");
    }
    if (Report.ItemsProduced != ExpectedItemsProduced)
    {
        Fail("ItemsProduced mismatch");
    }
    // 控制实验：传送带对照组必须复现历史校验和；管道组校验和不同但产出必须一致。
    const std::uint64_t LegacyChecksum = 0x4F7F8353CF2A0D05ull;
    const std::uint64_t WantedChecksum = Config.bLegacyBelts ? LegacyChecksum : ExpectedChecksum;
    if (Report.Checksum != WantedChecksum)
    {
        Fail(Config.bLegacyBelts ? "legacy belt control checksum mismatch"
                                 : "checksum mismatch (simulation or layout changed)");
    }
    // 所有合流产物必须已经进箱（没有卡在合流出口管道/机械臂里）。
    const Sim::Machine* MergeInserter = World.FindMachineAt(X(19), Y(2));
    if (MergeInserter == nullptr || MergeInserter->HeldItem != Data::InvalidId)
    {
        Fail("merge output inserter still holding an item");
    }
    if (const Sim::PipeNode* MergePipe = World.FindPipeAt(X(18), Y(2)))
    {
        if (MergePipe->Count != 0)
        {
            Fail("merge output pipe not drained");
        }
    }
    else if (const Sim::Belt* MergeBelt = World.FindBeltAt(X(18), Y(2)))
    {
        if (MergeBelt->Count != 0)
        {
            Fail("merge output belt not drained");
        }
    }
    if (CountChestItems(*OutputChest) != ExpectedMotors + ExpectedCircuits)
    {
        Fail("output chest has unexpected items");
    }

    // 还原一个可读的产出摘要，控制台/demo 直接打印。
    Report.Log.push_back(SummaryLine(Report));
    if (Report.Error.empty())
    {
        Report.Log.push_back("PASS: fixed layout + fixed feed + deterministic checksum");
        Report.bOk = true;
    }
    else
    {
        Report.Log.push_back("FAIL: " + Report.Error);
    }
    return Report;
}

} // namespace World::Game
