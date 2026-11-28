// world - S13.3 管道物流核心测试（流量 / 守恒 / 回压 / 泵 / 确定性 / 迁移 / junction 公平性）。
//
// 这些用例只依赖引擎无关的 Core：命令 → 固定步 → 检查节点缓冲、统计与校验和。
// 管道节点一个格子只存一种物品（Phase 1 不做多物品混合），所以测试用的管道链都留了
// 足够余量，避免「不同类型的物品同时占住节点」这种真实玩法里也会遇到的设计限制。
#include "TestMain.h"

#include "FactorySim/Core/Generated/DataTables.h"
#include "FactorySim/Core/Sim/SimWorld.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace World;
using namespace World::Sim;

namespace
{

std::uint16_t Def(const char* Key)
{
    return Data::FindMachineId(Key);
}

std::uint16_t Item(const char* Key)
{
    return Data::FindItemId(Key);
}

const char* PipeKeyForTier(int Tier)
{
    switch (Tier)
    {
    case 2:
        return "pipe_t2";
    case 3:
        return "pipe_t3";
    default:
        return "pipe_t1";
    }
}

void BuildPipe(SimWorld& World, std::int32_t X, std::int32_t Y, std::uint8_t Rotation,
               int Tier = 1)
{
    World.Enqueue(SimCommand::BuildPipe(X, Y, Def(PipeKeyForTier(Tier)), Rotation));
}

void SeedPipe(SimWorld& World, std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
              std::uint32_t Count)
{
    World.Enqueue(SimCommand::SeedPipeItem(X, Y, ItemId, Count));
}

/// 建一排直线管道（向东），返回节点数。
void BuildEastChain(SimWorld& World, std::int32_t FirstX, std::int32_t Y, std::int32_t Count,
                     int Tier = 1)
{
    for (std::int32_t Index = 0; Index < Count; ++Index)
    {
        BuildPipe(World, FirstX + Index, Y, 1, Tier);
    }
}

std::uint32_t NodeCount(const SimWorld& World, std::int32_t X, std::int32_t Y)
{
    const PipeNode* Node = World.FindPipeAt(X, Y);
    return Node != nullptr ? Node->Count : 0;
}

std::uint32_t ChainItems(const SimWorld& World, std::int32_t FirstX, std::int32_t Y,
                         std::int32_t Count)
{
    std::uint32_t Total = 0;
    for (std::int32_t Index = 0; Index < Count; ++Index)
    {
        Total += NodeCount(World, FirstX + Index, Y);
    }
    return Total;
}

void Step(SimWorld& World, int Count = 1)
{
    for (int Index = 0; Index < Count; ++Index)
    {
        World.Step();
    }
}

} // namespace

// ---------------------------------------------------------------------------
// 1) 数据：3 档流量 10/20/40 + 泵
// ---------------------------------------------------------------------------

TEST("pipe.data_tiers")
{
    const Data::MachineDef* T1 = Sim::LookupMachine(Def("pipe_t1"));
    const Data::MachineDef* T2 = Sim::LookupMachine(Def("pipe_t2"));
    const Data::MachineDef* T3 = Sim::LookupMachine(Def("pipe_t3"));
    const Data::MachineDef* Pump = Sim::LookupMachine(Def("pipe_pump"));
    REQUIRE(T1 != nullptr);
    REQUIRE(T2 != nullptr);
    REQUIRE(T3 != nullptr);
    REQUIRE(Pump != nullptr);

    CHECK(T1->Kind == Data::MachineKind::Pipe);
    CHECK(T2->Kind == Data::MachineKind::Pipe);
    CHECK(T3->Kind == Data::MachineKind::Pipe);
    CHECK_EQ(T1->PipeTier, static_cast<std::uint8_t>(1));
    CHECK_EQ(T2->PipeTier, static_cast<std::uint8_t>(2));
    CHECK_EQ(T3->PipeTier, static_cast<std::uint8_t>(3));
    CHECK_EQ(T1->PipeFlowPerSecond, 10);
    CHECK_EQ(T2->PipeFlowPerSecond, 20);
    CHECK_EQ(T3->PipeFlowPerSecond, 40);
    CHECK(!T1->bPipePump);
    CHECK(Pump->bPipePump);
    CHECK_EQ(Pump->PipeFlowPerSecond, 20);

    // 建造物品复用「管道 I/II/III」（稳定 Key 保留 belt_t1..3，显示名已改管道）。
    CHECK_EQ(T1->BuildItemId, Item("belt_t1"));
    CHECK_EQ(T2->BuildItemId, Item("belt_t2"));
    CHECK_EQ(T3->BuildItemId, Item("belt_t3"));
    printf("  pipe.data: t1=%d/s t2=%d/s t3=%d/s pump=%d/s\n", T1->PipeFlowPerSecond,
           T2->PipeFlowPerSecond, T3->PipeFlowPerSecond, Pump->PipeFlowPerSecond);
}

// ---------------------------------------------------------------------------
// 2) 流量：tier1/2/3 每 tick 1/2/4 件
// ---------------------------------------------------------------------------

TEST("pipe.flow_tier_rates")
{
    for (const int Tier : {1, 2, 3})
    {
        SimWorld World(7u);
        BuildPipe(World, 0, 0, 1, Tier);
        BuildPipe(World, 1, 0, 1, Tier);
        Step(World);
        SeedPipe(World, 0, 0, Item("iron_plate"), 4);
        Step(World);
        // 10/20/40 件每秒 ÷ 10 tick/s = 1/2/4 件每 tick。
        const std::uint32_t Expected = 1u << (Tier - 1);
        printf("  pipe.flow tier=%d A=%u B=%u transfers=%llu\n", Tier, NodeCount(World, 0, 0),
               NodeCount(World, 1, 0),
               static_cast<unsigned long long>(World.GetStats().PipeTransfers));
        if (NodeCount(World, 0, 0) != 4u - Expected || NodeCount(World, 1, 0) != Expected ||
            World.GetStats().PipeTransfers != static_cast<std::uint64_t>(Expected))
        {
            printf("  MISMATCH tier=%d A=%u B=%u transfers=%llu expected=%u\n", Tier,
                   NodeCount(World, 0, 0), NodeCount(World, 1, 0),
                   static_cast<unsigned long long>(World.GetStats().PipeTransfers), Expected);
        }
        CHECK_EQ(NodeCount(World, 0, 0), 4u - Expected);
        CHECK_EQ(NodeCount(World, 1, 0), Expected);
        CHECK_EQ(World.GetStats().PipeItemCount, 4u);
        CHECK_EQ(World.GetStats().PipeTransfers, static_cast<std::uint64_t>(Expected));
    }
}

// ---------------------------------------------------------------------------
// 3) 守恒 + 链式延迟：每 tick 前进一格，总数不变
// ---------------------------------------------------------------------------

TEST("pipe.chain_conservation")
{
    SimWorld World(11u);
    BuildEastChain(World, 0, 0, 4);
    Step(World);
    SeedPipe(World, 0, 0, Item("copper_plate"), 4);
    Step(World);
    for (int Tick = 0; Tick < 6; ++Tick)
    {
        CHECK_EQ(ChainItems(World, 0, 0, 4), 4u);
        CHECK_EQ(World.GetStats().PipeItemCount, 4u);
        Step(World);
    }
    // 全部到达最后一根管道（不再有下游边，停在那里）。
    CHECK_EQ(NodeCount(World, 3, 0), 4u);
    CHECK_EQ(ChainItems(World, 0, 0, 4), 4u);
    CHECK(World.GetStats().PipeTransfers >= 4u);
}

// ---------------------------------------------------------------------------
// 4) 回压：下游满 → 上游不动（不丢件）
// ---------------------------------------------------------------------------

TEST("pipe.backpressure")
{
    SimWorld World(13u);
    BuildPipe(World, 0, 0, 1);
    BuildPipe(World, 1, 0, 1);
    Step(World);
    SeedPipe(World, 1, 0, Item("steel_plate"), 4); // 下游满
    SeedPipe(World, 0, 0, Item("iron_plate"), 4);
    Step(World, 3);
    CHECK_EQ(NodeCount(World, 0, 0), 4u); // 上游暂停，物品没被吞
    CHECK_EQ(NodeCount(World, 1, 0), 4u);
    CHECK_EQ(World.GetStats().PipeItemCount, 8u);
    // 拆掉下游：回压解除但上游也没有去处，物品留在原节点（不丢件、不崩溃）。
    World.Enqueue(SimCommand::RemoveTile(1, 0));
    Step(World);
    Step(World);
    CHECK(World.FindPipeAt(1, 0) == nullptr);
    CHECK_EQ(NodeCount(World, 0, 0), 4u);
    CHECK_EQ(World.GetStats().PipeItemCount, 4u);
}

// ---------------------------------------------------------------------------
// 5) 机械臂接口：机器 → 管道 0.5 s/件（与传送带/机械臂同一套状态机）
// ---------------------------------------------------------------------------

TEST("pipe.inserter_interface")
{
    SimWorld World(17u);
    World.Enqueue(SimCommand::BuildMachine(0, 0, Def("chest")));
    World.Enqueue(SimCommand::BuildMachine(1, 0, Def("inserter"), 1)); // 西取东放
    BuildPipe(World, 2, 0, 1);
    // 机械臂要电：发电机 (0,2) 3×2 + 电线杆，和机械臂相距 1 格 → 同一张电网。
    World.Enqueue(SimCommand::BuildMachine(0, 2, Def("generator")));
    World.Enqueue(SimCommand::BuildMachine(4, 2, Def("power_pole")));
    World.Enqueue(SimCommand::InsertItems(0, 0, Item("iron_plate"), 10));
    World.Enqueue(SimCommand::InsertItems(0, 2, Item("coal"), 20));
    Step(World);

    const Machine* Inserter = World.FindMachineAt(1, 0);
    REQUIRE(Inserter != nullptr);
    int TicksToFirst = 0;
    for (int Tick = 0; Tick < 40 && NodeCount(World, 2, 0) == 0; ++Tick)
    {
        Step(World);
        ++TicksToFirst;
    }
    CHECK_EQ(NodeCount(World, 2, 0), 1u);
    CHECK(TicksToFirst > 0 && TicksToFirst <= 10);
    // 机械臂一次完整循环固定 15 tick（取 5 + 放 5 + 返回 5），所以第二件在 15 tick 后。
    const int FirstArrivalTick = TicksToFirst;
    int SecondArrivalTick = 0;
    for (int Tick = 0; Tick < 40 && NodeCount(World, 2, 0) < 2; ++Tick)
    {
        Step(World);
        ++SecondArrivalTick;
    }
    CHECK_EQ(NodeCount(World, 2, 0), 2u);
    // 机械臂：取 5 + 放 5 + 返回 5 = 15 tick 一件；首次取件发生在建好当 tick，
    // 所以两个「到达管道」的间隔是 15 - 4 = 11 tick（与传送带上的机械臂节拍一致）。
    CHECK_EQ(SecondArrivalTick, 11);
    printf("  pipe.inserter: first=%d tick second=+%d tick\n", FirstArrivalTick,
           SecondArrivalTick);
    (void)Inserter;
}

// ---------------------------------------------------------------------------
// 6) 泵：同一连通分量内压力 ×2（流量翻倍），仍然守恒
// ---------------------------------------------------------------------------

TEST("pipe.pump_boost")
{
    SimWorld Baseline(19u);
    BuildPipe(Baseline, 0, 0, 1);
    BuildPipe(Baseline, 1, 0, 1);
    Step(Baseline);
    SeedPipe(Baseline, 0, 0, Item("iron_plate"), 4);
    Step(Baseline);
    CHECK_EQ(NodeCount(Baseline, 1, 0), 1u);

    SimWorld Pumped(19u);
    BuildPipe(Pumped, 0, 0, 1);
    BuildPipe(Pumped, 1, 0, 1);
    // 与 (0,0) 相邻的泵：把整个连通分量的压力翻倍。
    Pumped.Enqueue(SimCommand::BuildPipe(0, 1, Def("pipe_pump"), 1));
    Step(Pumped);
    const PipeNode* PumpNode = Pumped.FindPipeAt(0, 1);
    REQUIRE(PumpNode != nullptr);
    CHECK(PumpNode->Kind == PipeNodeKind::Pump);
    CHECK_EQ(PumpNode->Pressure, static_cast<std::uint8_t>(2));
    SeedPipe(Pumped, 0, 0, Item("iron_plate"), 4);
    Step(Pumped);
    CHECK_EQ(NodeCount(Pumped, 0, 0), 2u); // 4 - 2
    CHECK_EQ(NodeCount(Pumped, 1, 0), 2u);
    CHECK_EQ(Pumped.GetStats().PipeItemCount, 4u); // 没有凭空多件
    CHECK(Pumped.GetStats().PipeTransfers > Baseline.GetStats().PipeTransfers);
}

TEST("pipe.pump_pressure_is_per_network")
{
    SimWorld World(23u);
    BuildPipe(World, 0, 0, 1); // 网络 A（有泵）
    BuildPipe(World, 1, 0, 1);
    World.Enqueue(SimCommand::BuildPipe(0, 1, Def("pipe_pump"), 1));
    BuildPipe(World, 10, 0, 1); // 网络 B（无泵，和 A 不相邻）
    BuildPipe(World, 11, 0, 1);
    Step(World);
    const PipeNode* A0 = World.FindPipeAt(0, 0);
    const PipeNode* A1 = World.FindPipeAt(1, 0);
    const PipeNode* B0 = World.FindPipeAt(10, 0);
    const PipeNode* B1 = World.FindPipeAt(11, 0);
    REQUIRE(A0 != nullptr && A1 != nullptr && B0 != nullptr && B1 != nullptr);
    CHECK_EQ(A0->Pressure, static_cast<std::uint8_t>(2));
    CHECK_EQ(A1->Pressure, static_cast<std::uint8_t>(2));
    CHECK_EQ(B0->Pressure, static_cast<std::uint8_t>(1));
    CHECK_EQ(B1->Pressure, static_cast<std::uint8_t>(1));
}

// ---------------------------------------------------------------------------
// 7) 节点种类：接头 / 机器接口 / 泵
// ---------------------------------------------------------------------------

TEST("pipe.node_kinds")
{
    SimWorld World(29u);
    World.Enqueue(SimCommand::BuildMachine(3, 0, Def("furnace"))); // 2×2，覆盖 (3,0)..(4,1)
    BuildPipe(World, 2, 0, 1); // 朝东，正好指向机器 → MachinePort
    BuildPipe(World, 0, 0, 1);
    BuildPipe(World, 1, 0, 1);
    World.Enqueue(SimCommand::BuildPipe(5, 0, Def("pipe_pump"), 1));
    Step(World);
    const PipeNode* Port = World.FindPipeAt(2, 0);
    const PipeNode* Joint = World.FindPipeAt(0, 0);
    const PipeNode* Pump = World.FindPipeAt(5, 0);
    REQUIRE(Port != nullptr);
    REQUIRE(Joint != nullptr);
    REQUIRE(Pump != nullptr);
    CHECK(Port->Kind == PipeNodeKind::MachinePort);
    CHECK(Joint->Kind == PipeNodeKind::Joint);
    CHECK(Pump->Kind == PipeNodeKind::Pump);
    printf("  pipe.kinds: %s / %s / %s\n", PipeNodeKindKey(Port->Kind),
           PipeNodeKindKey(Joint->Kind), PipeNodeKindKey(Pump->Kind));
}

// ---------------------------------------------------------------------------
// 8) 确定性：同命令序列 → 同校验和；快照往返 → 同校验和
// ---------------------------------------------------------------------------

TEST("pipe.determinism_and_snapshot")
{
    auto Run = []() -> SimWorld
    {
        SimWorld World(31u);
        BuildEastChain(World, 0, 0, 6);
        BuildPipe(World, 2, 1, 1);
        World.Enqueue(SimCommand::BuildPipe(2, 1, Def("pipe_pump"), 1));
        Step(World);
        SeedPipe(World, 0, 0, Item("iron_plate"), 4);
        Step(World, 25);
        return World;
    };
    SimWorld First = Run();
    SimWorld Second = Run();
    CHECK_EQ(First.Checksum(), Second.Checksum());
    CHECK(First.GetStats().PipeTransfers > 0u);
    CHECK_EQ(First.GetStats().PipeCount, 7u);

    SimWorld Restored(31u);
    const char* Error = nullptr;
    REQUIRE(Restored.ApplySnapshot(First.BuildSnapshot(), &Error));
    CHECK_EQ(Restored.Checksum(), First.Checksum());
    CHECK_EQ(Restored.GetStats().PipeCount, First.GetStats().PipeCount);
    CHECK_EQ(Restored.GetStats().PipeItemCount, First.GetStats().PipeItemCount);
    CHECK_EQ(Restored.GetStats().PipeTransfers, First.GetStats().PipeTransfers);
    CHECK_EQ(Restored.Pipes().Edges().size(), First.Pipes().Edges().size());
}

// ---------------------------------------------------------------------------
// 9) 拆除/重建：拆中间节点会断开边，不崩溃、不丢别的节点
// ---------------------------------------------------------------------------

TEST("pipe.remove_and_rebuild")
{
    SimWorld World(37u);
    BuildEastChain(World, 0, 0, 3);
    Step(World);
    CHECK_EQ(World.GetStats().PipeCount, 3u);
    CHECK_EQ(World.Pipes().Edges().size(), 2u);

    World.Enqueue(SimCommand::RemoveTile(1, 0));
    Step(World);
    CHECK_EQ(World.GetStats().PipeCount, 2u);
    // (0,0) 朝向 (1,0) 已经没有管道 → 无边；(2,0) 没有下游 → 无边。
    CHECK_EQ(World.Pipes().Edges().size(), 0u);
    SeedPipe(World, 0, 0, Item("iron_plate"), 2);
    Step(World);
    const PipeNode* Head = World.FindPipeAt(0, 0);
    REQUIRE(Head != nullptr);
    CHECK_EQ(Head->Count, 2u); // 没有下游，物品留在原地（不丢件）
}

// ---------------------------------------------------------------------------
// 10) 统计：PipeCount / PipeItemCount / PipeTransfers
// ---------------------------------------------------------------------------

TEST("pipe.stats")
{
    SimWorld World(41u);
    BuildEastChain(World, 0, 0, 3);
    Step(World);
    SeedPipe(World, 0, 0, Item("iron_plate"), 4);
    Step(World, 5);
    const SimStats& Stats = World.GetStats();
    CHECK_EQ(Stats.PipeCount, 3u);
    CHECK_EQ(Stats.PipeItemCount, 4u);
    CHECK(Stats.PipeTransfers >= 4u);
    CHECK_EQ(Stats.BeltCount, 0u); // 管道不再算传送带
    CHECK_EQ(Stats.BeltItemCount, 0u);
    printf("  pipe.stats: pipes=%u items=%u transfers=%llu\n", Stats.PipeCount,
           Stats.PipeItemCount, static_cast<unsigned long long>(Stats.PipeTransfers));
}

// ---------------------------------------------------------------------------
// 11) junction：splitter 1 进 3 出，轮询公平
// ---------------------------------------------------------------------------

TEST("pipe.junction_splitter_fairness")
{
    SimWorld World(43u);
    const std::uint16_t Plate = Item("iron_plate");
    World.Enqueue(SimCommand::BuildMachine(5, 5, Def("splitter"), 1)); // 朝东
    BuildPipe(World, 4, 5, 1);                                         // 输入（朝本机）
    // 出口链：前方 6..9 向东；南 5,4..1 向南；北 5,6..9 向北（每条 4 格，留足空间）。
    for (std::int32_t Index = 0; Index < 4; ++Index)
    {
        BuildPipe(World, 6 + Index, 5, 1);
        BuildPipe(World, 5, 4 - Index, 2);
        BuildPipe(World, 5, 6 + Index, 0);
    }
    Step(World);

    for (int Round = 0; Round < 3; ++Round)
    {
        SeedPipe(World, 4, 5, Plate, 4);
        Step(World, 4);
    }
    const std::uint32_t Front = ChainItems(World, 6, 5, 4);
    const std::uint32_t South = NodeCount(World, 5, 4) + NodeCount(World, 5, 3) +
                                NodeCount(World, 5, 2) + NodeCount(World, 5, 1);
    const std::uint32_t North = NodeCount(World, 5, 6) + NodeCount(World, 5, 7) +
                                NodeCount(World, 5, 8) + NodeCount(World, 5, 9);
    CHECK_EQ(Front, 4u);
    CHECK_EQ(South, 4u);
    CHECK_EQ(North, 4u);
    CHECK_EQ(NodeCount(World, 4, 5), 0u); // 输入全被取走，没有吞件
    CHECK_EQ(World.GetStats().PipeItemCount, 12u);
    printf("  pipe.splitter: front=%u south=%u north=%u\n", Front, South, North);
}

TEST("pipe.junction_splitter_backpressure")
{
    SimWorld World(47u);
    const std::uint16_t Plate = Item("iron_plate");
    World.Enqueue(SimCommand::BuildMachine(5, 5, Def("splitter"), 1));
    BuildPipe(World, 4, 5, 1);
    BuildPipe(World, 6, 5, 1);
    BuildPipe(World, 5, 4, 2);
    BuildPipe(World, 5, 6, 0);
    Step(World);
    // 三个出口全部塞满 → splitter 不取件。
    SeedPipe(World, 6, 5, Plate, 4);
    SeedPipe(World, 5, 4, Plate, 4);
    SeedPipe(World, 5, 6, Plate, 4);
    SeedPipe(World, 4, 5, Plate, 4);
    Step(World, 3);
    CHECK_EQ(NodeCount(World, 4, 5), 4u);
    const Machine* Splitter = World.FindMachineAt(5, 5);
    REQUIRE(Splitter != nullptr);
    CHECK(Splitter->Status == MachineStatus::OutputFull);
}

// ---------------------------------------------------------------------------
// 12) junction：merger 3 进 1 出，输入公平轮询；输出满回压
// ---------------------------------------------------------------------------

TEST("pipe.junction_merger_fairness")
{
    SimWorld World(53u);
    const std::uint16_t A = Item("iron_plate");
    const std::uint16_t B = Item("copper_plate");
    const std::uint16_t C = Item("steel_plate");
    World.Enqueue(SimCommand::BuildMachine(5, 5, Def("merger"), 1)); // 朝东
    // 输出链留 12 格空间（12 件不会触发节点类型冲突/回压）。
    for (std::int32_t Index = 0; Index < 12; ++Index)
    {
        BuildPipe(World, 6 + Index, 5, 1);
    }
    BuildPipe(World, 4, 5, 1);  // 西输入
    BuildPipe(World, 5, 4, 0);  // 南输入（朝北指向 merger）
    BuildPipe(World, 5, 6, 2);  // 北输入（朝南指向 merger）
    Step(World);
    SeedPipe(World, 4, 5, A, 4);
    SeedPipe(World, 5, 4, B, 4);
    SeedPipe(World, 5, 6, C, 4);
    Step(World, 12);

    CHECK_EQ(NodeCount(World, 4, 5), 0u);
    CHECK_EQ(NodeCount(World, 5, 4), 0u);
    CHECK_EQ(NodeCount(World, 5, 6), 0u);
    CHECK_EQ(ChainItems(World, 6, 5, 12), 12u);
    CHECK_EQ(World.GetStats().PipeItemCount, 12u);

    // 输出链的分布：A/B/C 各 4 件（公平轮询），按「越远越早」重建 12 件的顺序。
    std::vector<std::uint16_t> Order;
    Order.reserve(12);
    for (std::int32_t Index = 17; Index >= 6; --Index)
    {
        const PipeNode* Node = World.FindPipeAt(Index, 5);
        REQUIRE(Node != nullptr);
        for (std::uint32_t Count = 0; Count < Node->Count; ++Count)
        {
            Order.push_back(Node->ItemId);
        }
    }
    CHECK_EQ(Order.size(), static_cast<std::size_t>(12));
    int SeenA = 0;
    int SeenB = 0;
    int SeenC = 0;
    for (std::size_t Index = 0; Index < Order.size(); ++Index)
    {
        if (Order[Index] == A)
        {
            ++SeenA;
        }
        else if (Order[Index] == B)
        {
            ++SeenB;
        }
        else if (Order[Index] == C)
        {
            ++SeenC;
        }
        if (Index < 6)
        {
            // 前 6 件应严格按 A,B,C,A,B,C 轮询。
            const std::uint16_t Expected = (Index % 3 == 0) ? A : (Index % 3 == 1 ? B : C);
            CHECK_EQ(Order[Index], Expected);
        }
    }
    CHECK_EQ(SeenA, 4);
    CHECK_EQ(SeenB, 4);
    CHECK_EQ(SeenC, 4);
    printf("  pipe.merger: A=%d B=%d C=%d order0..6=%u,%u,%u,%u,%u,%u\n", SeenA, SeenB, SeenC,
           static_cast<unsigned>(Order[0]), static_cast<unsigned>(Order[1]),
           static_cast<unsigned>(Order[2]), static_cast<unsigned>(Order[3]),
           static_cast<unsigned>(Order[4]), static_cast<unsigned>(Order[5]));
}

TEST("pipe.junction_merger_backpressure")
{
    SimWorld World(59u);
    const std::uint16_t A = Item("iron_plate");
    World.Enqueue(SimCommand::BuildMachine(5, 5, Def("merger"), 1));
    BuildPipe(World, 6, 5, 1); // 输出
    BuildPipe(World, 4, 5, 1); // 西输入
    BuildPipe(World, 5, 4, 0); // 南输入
    BuildPipe(World, 5, 6, 2); // 北输入
    Step(World);
    SeedPipe(World, 6, 5, A, 4); // 输出满
    SeedPipe(World, 4, 5, A, 4);
    SeedPipe(World, 5, 4, A, 4);
    SeedPipe(World, 5, 6, A, 4);
    Step(World, 4);
    CHECK_EQ(NodeCount(World, 4, 5), 4u);
    CHECK_EQ(NodeCount(World, 5, 4), 4u);
    CHECK_EQ(NodeCount(World, 5, 6), 4u);
    CHECK_EQ(NodeCount(World, 6, 5), 4u);
    const Machine* Merger = World.FindMachineAt(5, 5);
    REQUIRE(Merger != nullptr);
    CHECK(Merger->Status == MachineStatus::OutputFull);
}
