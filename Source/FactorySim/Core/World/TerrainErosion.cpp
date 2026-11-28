// world - S49b 河流侵蚀地形 v6：宏块侵蚀内核实现（引擎无关，仅 Core）。
//
// 见 TerrainErosion.h 的算法说明。这里只放「纯计算」：不做缓存、不做跨块加权、
// 不读时钟（除 BuildMilliseconds 的性能计数）、不用 std::random。
#include "FactorySim/Core/World/TerrainErosion.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

namespace World::WorldGen::Erosion
{
namespace
{

constexpr std::int32_t BucketCount = 65536;
constexpr std::int32_t Dx8[8] = {1, -1, 0, 0, 1, 1, -1, -1};
constexpr std::int32_t Dy8[8] = {0, 0, 1, -1, 1, -1, 1, -1};

/// 32 位雪崩哈希（与 ChunkCoord.h 的 Hash32 同构；这里自带一份，避免 Core 内部跨模块依赖）。
std::uint32_t HashU32(std::uint32_t Value) noexcept
{
    Value ^= Value >> 16;
    Value *= 0x7FEB352Du;
    Value ^= Value >> 15;
    Value *= 0x846CA68Bu;
    Value ^= Value >> 16;
    return Value;
}

/// SplitMix64：液滴侵蚀的固定随机源（纯整数，跨平台一致）。
struct FRng
{
    std::uint64_t State = 0;

    std::uint64_t Next() noexcept
    {
        std::uint64_t Z = (State += 0x9E3779B97F4A7C15ull);
        Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
        Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
        return Z ^ (Z >> 31);
    }

    /// [0,1)
    float NextUnit() noexcept
    {
        return static_cast<float>(Next() >> 40) * (1.0f / 16777216.0f);
    }
};

std::uint64_t MixSeed(std::uint32_t Seed, std::int32_t TileX, std::int32_t TileY) noexcept
{
    std::uint64_t Value = static_cast<std::uint64_t>(Seed) * 0xD6E8FEB86659FD93ull;
    Value ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(TileX)) << 32;
    Value ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(TileY)) * 0xA0761D6478BD642Full;
    Value ^= Value >> 29;
    Value *= 0xBF58476D1CE4E5B9ull;
    Value ^= Value >> 32;
    return Value;
}

/// 每次迭代复用的临时缓冲（一块宏块一次分配，迭代内不 realloc）。
struct FScratch
{
    std::int32_t Side = 0;
    std::int32_t Cells = 0;

    std::vector<float> Height; // 当前高程（cm）
    std::vector<float> Filled; // 填洼后的高程（cm）
    std::vector<float> Area;   // 汇流面积（格子数）
    std::vector<float> Temp;   // 山坡扩散的临时缓冲
    std::vector<float> Routing; // 填洼高程 + 微起伏抖动（只用于汇流方向）
    std::vector<std::int32_t> ChildCount; // 汇流森林的 CSR（下游 → 上游）
    std::vector<std::int32_t> ChildStart;
    std::vector<std::int32_t> ChildList;
    std::vector<std::int32_t> Cursor;
    std::vector<std::int32_t> Stack;

    std::vector<std::int32_t> Receiver; // 下游格（-1 = 出流口）
    std::vector<std::int32_t> Order;    // priority-flood 出队顺序（低 → 高）
    std::vector<std::uint8_t> Visited;

    // 单调桶队列（FIFO 链表）
    std::vector<std::int32_t> Next;
    std::vector<std::int32_t> Head;
    std::vector<std::int32_t> Tail;
    std::vector<std::int32_t> UsedBuckets;

    void Resize(std::int32_t InSide)
    {
        Side = InSide;
        Cells = Side * Side;
        Height.assign(static_cast<std::size_t>(Cells), 0.0f);
        Filled.assign(static_cast<std::size_t>(Cells), 0.0f);
        Area.assign(static_cast<std::size_t>(Cells), 0.0f);
        Temp.assign(static_cast<std::size_t>(Cells), 0.0f);
        Routing.assign(static_cast<std::size_t>(Cells), 0.0f);
        ChildCount.assign(static_cast<std::size_t>(Cells), 0);
        ChildStart.assign(static_cast<std::size_t>(Cells), 0);
        ChildList.assign(static_cast<std::size_t>(Cells), 0);
        Cursor.assign(static_cast<std::size_t>(Cells), 0);
        Stack.assign(static_cast<std::size_t>(Cells), 0);
        Receiver.assign(static_cast<std::size_t>(Cells), -1);
        Order.assign(static_cast<std::size_t>(Cells), 0);
        Visited.assign(static_cast<std::size_t>(Cells), 0);
        Next.assign(static_cast<std::size_t>(Cells), -1);
        Head.assign(static_cast<std::size_t>(BucketCount), -1);
        Tail.assign(static_cast<std::size_t>(BucketCount), -1);
        UsedBuckets.clear();
        UsedBuckets.reserve(4096);
    }

    void ResetQueue() noexcept
    {
        for (const std::int32_t Bucket : UsedBuckets)
        {
            Head[static_cast<std::size_t>(Bucket)] = -1;
            Tail[static_cast<std::size_t>(Bucket)] = -1;
        }
        UsedBuckets.clear();
    }

    void Push(std::int32_t Cell, std::int32_t Key) noexcept
    {
        const auto Index = static_cast<std::size_t>(Key);
        if (Head[Index] < 0)
        {
            Head[Index] = Cell;
            Tail[Index] = Cell;
            Next[static_cast<std::size_t>(Cell)] = -1;
            UsedBuckets.push_back(Key);
        }
        else
        {
            Next[static_cast<std::size_t>(Tail[Index])] = Cell;
            Tail[Index] = Cell;
            Next[static_cast<std::size_t>(Cell)] = -1;
        }
    }

    std::int32_t Pop(std::int32_t& InOutPointer) noexcept
    {
        while (InOutPointer < BucketCount)
        {
            const auto Index = static_cast<std::size_t>(InOutPointer);
            const std::int32_t Cell = Head[Index];
            if (Cell >= 0)
            {
                Head[Index] = Next[static_cast<std::size_t>(Cell)];
                if (Head[Index] < 0)
                {
                    Tail[Index] = -1;
                }
                return Cell;
            }
            ++InOutPointer;
        }
        return -1;
    }
};

/// 汇流抖动：16 m 格、平滑插值的确定性微起伏（cm）。用来在填洼平地上打破
/// priority-flood 的 ε 阶梯（否则水流会沿行/列走直线，形成网格状假水系）。
float FlowJitterAt(std::int32_t X, std::int32_t Y, std::uint32_t Seed) noexcept
{
    constexpr std::int32_t Lattice = 4; // 4 格 = 16 m
    const std::int32_t LX = X >= 0 ? X / Lattice : -((-X + Lattice - 1) / Lattice);
    const std::int32_t LY = Y >= 0 ? Y / Lattice : -((-Y + Lattice - 1) / Lattice);
    const float FX = static_cast<float>(X - LX * Lattice) / static_cast<float>(Lattice);
    const float FY = static_cast<float>(Y - LY * Lattice) / static_cast<float>(Lattice);
    const float TX = FX * FX * (3.0f - 2.0f * FX);
    const float TY = FY * FY * (3.0f - 2.0f * FY);
    const auto LatticeValue = [Seed](std::int32_t CellX, std::int32_t CellY) noexcept
    {
        std::uint32_t H = HashU32(Seed ^ 0x9E3779B1u);
        H = HashU32(H ^ static_cast<std::uint32_t>(CellX));
        H = HashU32(H ^ (static_cast<std::uint32_t>(CellY) + 0x85EBCA77u));
        return static_cast<float>(H >> 8) * (1.0f / 16777216.0f);
    };
    const float V00 = LatticeValue(LX, LY);
    const float V10 = LatticeValue(LX + 1, LY);
    const float V01 = LatticeValue(LX, LY + 1);
    const float V11 = LatticeValue(LX + 1, LY + 1);
    const float Top = V00 + TX * (V10 - V00);
    const float Bottom = V01 + TX * (V11 - V01);
    return Top + TY * (Bottom - Top);
}

/// priority-flood（单调桶队列）+ 同步求 receiver + 出队顺序。
///
/// 返回出队格数（应等于 Side²；少了说明参数异常）。桶队列的键是「填洼后高程」的
/// 16 位量化，push/pop 都是 O(1)，因此每次迭代是严格的 O(N·8)。
std::int32_t BuildFlow(
    FScratch& S,
    std::uint8_t* Mask,
    const std::int32_t* D8Offsets,
    float JitterCm,
    std::uint32_t JitterSeed) noexcept
{
    const std::int32_t Side = S.Side;
    const std::int32_t Cells = S.Cells;
    float* const Filled = S.Filled.data();
    const float* const Height = S.Height.data();
    std::uint8_t* const Visited = S.Visited.data();
    std::int32_t* const Receiver = S.Receiver.data();
    std::int32_t* const Order = S.Order.data();

    float MinH = std::numeric_limits<float>::max();
    float MaxH = -std::numeric_limits<float>::max();
    for (std::int32_t Index = 0; Index < Cells; ++Index)
    {
        const float H = Height[Index];
        Filled[Index] = H;
        MinH = std::min(MinH, H);
        MaxH = std::max(MaxH, H);
    }
    const float Range = std::max(1.0f, MaxH - MinH);
    const float Scale = static_cast<float>(BucketCount - 1) / Range;
    // ε 必须能被 float32 表示（1 万 cm 量级的 ulp ≈ 0.001 cm），也必须远小于坡度。
    const float Eps = std::max(0.01f, Range * 5.0e-7f);
    const auto Key = [MinH, Scale](float H) noexcept
    {
        const float T = (H - MinH) * Scale;
        const std::int32_t Bucket = static_cast<std::int32_t>(T);
        return Bucket < 0 ? 0 : (Bucket >= BucketCount ? BucketCount - 1 : Bucket);
    };

    // 一次性初始化：Visited / Receiver / 边界掩码（bit0 +x, bit1 -x, bit2 +y, bit3 -y 合法）。
    // 行主序写入，热循环里不再需要 / 和 %（宏块边长 768 的整数除法很贵）。
    for (std::int32_t Y = 0; Y < Side; ++Y)
    {
        const std::int32_t RowBase = Y * Side;
        for (std::int32_t X = 0; X < Side; ++X)
        {
            const std::int32_t Cell = RowBase + X;
            Visited[Cell] = 0;
            Receiver[Cell] = -1; // 边界 = 出流口（固定基准面）；内部格在下面重算
            Mask[Cell] = static_cast<std::uint8_t>((X > 0 ? 1 : 0) | (X < Side - 1 ? 2 : 0) |
                                                  (Y > 0 ? 4 : 0) | (Y < Side - 1 ? 8 : 0));
        }
    }
    S.ResetQueue();
    std::int32_t Pointer = 0;

    // 边界全部入队（开放边界），并按行主序固定顺序入队（确定性）。
    for (std::int32_t X = 0; X < Side; ++X)
    {
        for (const std::int32_t Y : {0, Side - 1})
        {
            const std::int32_t Cell = Y * Side + X;
            Visited[Cell] = 1;
            S.Push(Cell, Key(Filled[Cell]));
        }
    }
    for (std::int32_t Y = 1; Y < Side - 1; ++Y)
    {
        for (const std::int32_t X : {0, Side - 1})
        {
            const std::int32_t Cell = Y * Side + X;
            Visited[Cell] = 1;
            S.Push(Cell, Key(Filled[Cell]));
        }
    }

    // D4 priority-flood（单调桶队列 + FIFO）：只负责填洼与「由低到高」的出队顺序。
    // D4 足够保证每个内部格有严格更低的已访问邻居（它的发现者），因此顺序是拓扑序；
    // 汇流方向另做一遍 D8 最陡下降扫描（行主序，缓存友好），河道更自然。
    std::int32_t OrderCount = 0;
    for (;;)
    {
        const std::int32_t Cell = S.Pop(Pointer);
        if (Cell < 0)
        {
            break;
        }
        Order[OrderCount] = Cell;
        ++OrderCount;
        const float Center = Filled[Cell];
        const std::uint8_t M = Mask[Cell];
        if ((M & 1) != 0)
        {
            const std::int32_t Neighbor = Cell - 1;
            if (Visited[Neighbor] == 0)
            {
                Visited[Neighbor] = 1;
                float HN = Filled[Neighbor];
                if (HN <= Center)
                {
                    HN = Center + Eps;
                    Filled[Neighbor] = HN;
                }
                S.Push(Neighbor, Key(HN));
            }
        }
        if ((M & 2) != 0)
        {
            const std::int32_t Neighbor = Cell + 1;
            if (Visited[Neighbor] == 0)
            {
                Visited[Neighbor] = 1;
                float HN = Filled[Neighbor];
                if (HN <= Center)
                {
                    HN = Center + Eps;
                    Filled[Neighbor] = HN;
                }
                S.Push(Neighbor, Key(HN));
            }
        }
        if ((M & 4) != 0)
        {
            const std::int32_t Neighbor = Cell - Side;
            if (Visited[Neighbor] == 0)
            {
                Visited[Neighbor] = 1;
                float HN = Filled[Neighbor];
                if (HN <= Center)
                {
                    HN = Center + Eps;
                    Filled[Neighbor] = HN;
                }
                S.Push(Neighbor, Key(HN));
            }
        }
        if ((M & 8) != 0)
        {
            const std::int32_t Neighbor = Cell + Side;
            if (Visited[Neighbor] == 0)
            {
                Visited[Neighbor] = 1;
                float HN = Filled[Neighbor];
                if (HN <= Center)
                {
                    HN = Center + Eps;
                    Filled[Neighbor] = HN;
                }
                S.Push(Neighbor, Key(HN));
            }
        }
    }

    // 汇流方向：D8 最陡下降，作用在「填洼高程 + 16 m 微起伏抖动」上。
    // 抖动只影响方向，不影响最终高程；它把平地上的 ε 阶梯（沿行/列）打散成
    // 由地形微起伏主导的蜿蜒路径（否则会出现网格状假水系）。
    float* const Routing = S.Routing.data();
    if (JitterCm > 0.0f)
    {
        for (std::int32_t Y = 0; Y < Side; ++Y)
        {
            const std::int32_t RowBase = Y * Side;
            for (std::int32_t X = 0; X < Side; ++X)
            {
                const std::int32_t Cell = RowBase + X;
                Routing[Cell] = Filled[Cell] + JitterCm * FlowJitterAt(X, Y, JitterSeed);
            }
        }
    }
    else
    {
        std::memcpy(Routing, Filled, static_cast<std::size_t>(Cells) * sizeof(float));
    }

    for (std::int32_t Y = 1; Y < Side - 1; ++Y)
    {
        const std::int32_t RowBase = Y * Side;
        for (std::int32_t X = 1; X < Side - 1; ++X)
        {
            const std::int32_t Cell = RowBase + X;
            float BestH = Routing[Cell];
            std::int32_t Best = -1;
            // 回退：抖动可能制造出局部极小（假洼地）。填洼后的 Filled 面没有内部洼地，
            // 所以「Filled 最陡下降」一定能给出一个下游格，保证汇流森林连通到出流口
            // （否则流域会被打碎成无数小坑，汇流面积永远长不大、河道刻不出来）。
            float BestFilled = Filled[Cell];
            std::int32_t BestFallback = -1;
            for (std::int32_t K = 0; K < 8; ++K)
            {
                const std::int32_t Neighbor = Cell + D8Offsets[K];
                const float Route = Routing[Neighbor];
                if (Route < BestH)
                {
                    BestH = Route;
                    Best = Neighbor;
                }
                const float Fill = Filled[Neighbor];
                if (Fill < BestFilled)
                {
                    BestFilled = Fill;
                    BestFallback = Neighbor;
                }
            }
            Receiver[Cell] = Best >= 0 ? Best : BestFallback;
        }
    }

    // 拓扑序：汇流森林用 CSR 表示后从出流口做前序 DFS（下游 → 上游）。
    // 抖动让 receiver 不再严格按高程下降，所以不能再用 priority-flood 的出队顺序，
    // 必须显式求拓扑序（隐式解的 H[down] 必须已经更新过）。
    std::int32_t* const ChildCount = S.ChildCount.data();
    std::int32_t* const ChildStart = S.ChildStart.data();
    std::int32_t* const ChildList = S.ChildList.data();
    std::int32_t* const Cursor = S.Cursor.data();
    std::int32_t* const Stack = S.Stack.data();
    std::memset(ChildCount, 0, static_cast<std::size_t>(Cells) * sizeof(std::int32_t));
    for (std::int32_t Cell = 0; Cell < Cells; ++Cell)
    {
        const std::int32_t Down = Receiver[Cell];
        if (Down >= 0)
        {
            ++ChildCount[Down];
        }
    }
    std::int32_t Running = 0;
    for (std::int32_t Cell = 0; Cell < Cells; ++Cell)
    {
        ChildStart[Cell] = Running;
        Cursor[Cell] = Running;
        Running += ChildCount[Cell];
    }
    for (std::int32_t Cell = 0; Cell < Cells; ++Cell)
    {
        const std::int32_t Down = Receiver[Cell];
        if (Down >= 0)
        {
            ChildList[Cursor[Down]++] = Cell;
        }
    }

    std::int32_t Top = 0;
    for (std::int32_t Cell = 0; Cell < Cells; ++Cell)
    {
        if (Receiver[Cell] < 0)
        {
            Stack[Top++] = Cell;
        }
    }
    std::int32_t NewOrderCount = 0;
    while (Top > 0)
    {
        const std::int32_t Cell = Stack[--Top];
        Order[NewOrderCount++] = Cell;
        const std::int32_t Start = ChildStart[Cell];
        const std::int32_t Count = ChildCount[Cell];
        for (std::int32_t Index = Start; Index < Start + Count; ++Index)
        {
            Stack[Top++] = ChildList[Index];
        }
    }
    // 森林覆盖全部格子（每个格子最终都流向某个出流口）；异常时退回 flood 顺序。
    if (NewOrderCount != Cells)
    {
        return OrderCount;
    }
    return NewOrderCount;
}

/// 汇流累积：按出队顺序反向（高 → 低）把面积推给下游。A 含自身。
void AccumulateFlow(FScratch& S, std::int32_t OrderCount) noexcept
{
    std::fill(S.Area.begin(), S.Area.end(), 0.0f);
    for (std::int32_t Index = OrderCount - 1; Index >= 0; --Index)
    {
        const std::int32_t Cell = S.Order[static_cast<std::size_t>(Index)];
        const auto CellIndex = static_cast<std::size_t>(Cell);
        S.Area[CellIndex] += 1.0f;
        const std::int32_t Down = S.Receiver[CellIndex];
        if (Down >= 0)
        {
            S.Area[static_cast<std::size_t>(Down)] += S.Area[CellIndex];
        }
    }
}

/// 隐式 stream power 一步：H ← (H + U·dt + C·H_down) / (1 + C)，C = K·A^m·dt/dx。
/// n = 1 时这是精确的隐式线性解；按出队顺序（低 → 高）扫，下游先算完。
void StreamPowerStep(
    FScratch& S,
    std::int32_t OrderCount,
    const std::vector<float>& UpliftRate,
    bool bUseSqrt,
    float K,
    float M,
    float CellCm,
    float ChannelInitArea,
    bool bOpenBoundary) noexcept
{
    const float InverseCell = 1.0f / CellCm;
    if (bUseSqrt)
    {
        for (std::int32_t Index = 0; Index < OrderCount; ++Index)
        {
            const std::int32_t Cell = S.Order[static_cast<std::size_t>(Index)];
            const auto CellIndex = static_cast<std::size_t>(Cell);
            const std::int32_t Down = S.Receiver[CellIndex];
            const float Uplift = UpliftRate[CellIndex];
            if (Down < 0)
            {
                // 出流口：主循环里钉住（干净基准面），开流阶段只抬升不下切。
                if (bOpenBoundary)
                {
                    S.Height[CellIndex] += Uplift;
                }
                continue;
            }
            // 河道起始面积：A <= InitArea 的格子（山坡/分水岭）只抬升、不下切。
            const float A = S.Area[CellIndex] - ChannelInitArea;
            if (A <= 0.0f)
            {
                S.Height[CellIndex] += Uplift;
                continue;
            }
            const float C = K * std::sqrt(A) * InverseCell;
            S.Height[CellIndex] =
                (S.Height[CellIndex] + Uplift + C * S.Height[static_cast<std::size_t>(Down)]) / (1.0f + C);
        }
        return;
    }

    for (std::int32_t Index = 0; Index < OrderCount; ++Index)
    {
        const std::int32_t Cell = S.Order[static_cast<std::size_t>(Index)];
        const auto CellIndex = static_cast<std::size_t>(Cell);
        const std::int32_t Down = S.Receiver[CellIndex];
        const float Uplift = UpliftRate[CellIndex];
        if (Down < 0)
        {
            if (bOpenBoundary)
            {
                S.Height[CellIndex] += Uplift;
            }
            continue;
        }
        const float A = S.Area[CellIndex] - ChannelInitArea;
        if (A <= 0.0f)
        {
            S.Height[CellIndex] += Uplift;
            continue;
        }
        const float C = K * std::pow(A, M) * InverseCell;
        S.Height[CellIndex] =
            (S.Height[CellIndex] + Uplift + C * S.Height[static_cast<std::size_t>(Down)]) / (1.0f + C);
    }
}

/// 山坡扩散（creep）：中心格向四邻均值靠拢，强度 = Strength（0..1），边界不动。
///
/// 阈值山坡：坡度超过 SlopeCapCmPerCm（cm/cm，1.0 = 45°）面时扩散被压到
/// SlopeFloorQ16，让陡崖/山脊保持锋利；平缓地形的扩散足量，不会被 1 格宽的
/// 河道刻槽在格尺度上「搓成灯芯绒」。这是河道刻蚀与山坡搬运的经典分工
/// （threshold hillslope：陡坡由崩塌控制，缓坡由蠕移控制）。
void HillslopeDiffuse(
    FScratch& S, float Strength, float SlopeCapCmPerCm, float SlopeFloorQ16, float CellCm) noexcept
{
    const std::int32_t Side = S.Side;
    const float InvScale = 1.0f / (2.0f * CellCm);
    const float InverseCap = SlopeCapCmPerCm > 0.0f ? 1.0f / SlopeCapCmPerCm : 0.0f;
    for (std::int32_t Y = 1; Y < Side - 1; ++Y)
    {
        const std::int32_t RowBase = Y * Side;
        for (std::int32_t X = 1; X < Side - 1; ++X)
        {
            const std::int32_t Cell = RowBase + X;
            const auto CellIndex = static_cast<std::size_t>(Cell);
            const float NeighborMean = 0.25f * (S.Height[CellIndex - 1] + S.Height[CellIndex + 1] +
                                                S.Height[static_cast<std::size_t>(Cell - Side)] +
                                                S.Height[static_cast<std::size_t>(Cell + Side)]);
            float Gate = 1.0f;
            if (InverseCap > 0.0f)
            {
                const float Gx = (S.Height[CellIndex + 1] - S.Height[CellIndex - 1]) * InvScale;
                const float Gy =
                    (S.Height[static_cast<std::size_t>(Cell + Side)] -
                     S.Height[static_cast<std::size_t>(Cell - Side)]) *
                    InvScale;
                const float Slope = std::sqrt(Gx * Gx + Gy * Gy);
                Gate = std::clamp(1.0f - Slope * InverseCap, 0.0f, 1.0f);
                Gate = SlopeFloorQ16 + (1.0f - SlopeFloorQ16) * Gate;
            }
            S.Temp[CellIndex] = S.Height[CellIndex] + Strength * Gate * (NeighborMean - S.Height[CellIndex]);
        }
    }
    for (std::int32_t Y = 1; Y < Side - 1; ++Y)
    {
        const std::int32_t RowBase = Y * Side;
        for (std::int32_t X = 1; X < Side - 1; ++X)
        {
            const std::int32_t Cell = RowBase + X;
            const auto CellIndex = static_cast<std::size_t>(Cell);
            S.Height[CellIndex] = S.Temp[CellIndex];
        }
    }
}

/// 塌落（talus）松弛：把超过塌落角的局部坡度削平 —— 陡格把多余的岩屑搬到下坡邻格。
///
/// 为什么需要它：stream power 只按流量下切，不限制残留立壁；显式河道下切也会在
/// 4 m 网格上留下接近垂直的槽壁。v6 的坡度 p99 里那一截 68–78° 就是这些立壁。
/// 塌落角是碎屑坡的物理上限（岩石 40–60°，松散碎屑 30–35°），超过它的坡在现实里
/// 会立刻崩塌成岩屑锥。这里按「超出的那部分落差 × Strength / 2」在每一对邻格间搬运，
/// 一遍即可把一对邻格的落差压到塌落角以内，多遍处理多邻格叠加的情况。
///
/// 确定性：固定行主序、固定邻格顺序；先把位移累加到 Delta，再统一写回（不依赖遍历序），
/// 边界一圈不参与（光晕边缘的残差必须保持 →0，跨块淡化才有干净端点）。
void TalusRelax(
    FScratch& S, float TanMax, float Strength, std::int32_t Passes, float CellCm) noexcept
{
    if (TanMax <= 0.0f || Strength <= 0.0f || Passes <= 0 || CellCm <= 0.0f)
    {
        return;
    }
    const std::int32_t Side = S.Side;
    const float MaxDrop = TanMax * CellCm;
    std::vector<float> Delta(static_cast<std::size_t>(Side) * static_cast<std::size_t>(Side), 0.0f);
    for (std::int32_t Pass = 0; Pass < Passes; ++Pass)
    {
        std::fill(Delta.begin(), Delta.end(), 0.0f);
        for (std::int32_t Y = 1; Y < Side - 1; ++Y)
        {
            for (std::int32_t X = 1; X < Side - 1; ++X)
            {
                const std::int32_t Cell = Y * Side + X;
                const auto CellIndex = static_cast<std::size_t>(Cell);
                const float Center = S.Height[CellIndex];
                // 只朝 +X / +Y 两个方向处理每一对邻格（每对只算一次，位移一正一负）。
                for (std::int32_t Dir = 0; Dir < 2; ++Dir)
                {
                    const std::int32_t Neighbor = Dir == 0 ? Cell + 1 : Cell + Side;
                    const auto NeighborIndex = static_cast<std::size_t>(Neighbor);
                    const float Other = S.Height[NeighborIndex];
                    const float Drop = Center - Other;
                    const float Excess = std::fabs(Drop) - MaxDrop;
                    if (Excess <= 0.0f)
                    {
                        continue;
                    }
                    const float Move = 0.5f * Strength * Excess;
                    if (Drop > 0.0f)
                    {
                        Delta[CellIndex] -= Move;
                        Delta[NeighborIndex] += Move;
                    }
                    else
                    {
                        Delta[CellIndex] += Move;
                        Delta[NeighborIndex] -= Move;
                    }
                }
            }
        }
        for (std::int32_t Y = 1; Y < Side - 1; ++Y)
        {
            for (std::int32_t X = 1; X < Side - 1; ++X)
            {
                const auto CellIndex = static_cast<std::size_t>(Y * Side + X);
                S.Height[CellIndex] += Delta[CellIndex];
            }
        }
    }
}

/// 双线性采样（格坐标 = 格心下标空间，clamp 到网格内）。液滴用。
float SampleCellGrid(const std::vector<float>& Grid, std::int32_t Side, double GX, double GY) noexcept
{
    const double FX = std::floor(GX);
    const double FY = std::floor(GY);
    const double TX = GX - FX;
    const double TY = GY - FY;
    std::int32_t IX = static_cast<std::int32_t>(FX);
    std::int32_t IY = static_cast<std::int32_t>(FY);
    IX = std::clamp(IX, 0, Side - 2);
    IY = std::clamp(IY, 0, Side - 2);
    const auto Row = static_cast<std::size_t>(IY) * static_cast<std::size_t>(Side) + static_cast<std::size_t>(IX);
    const float H00 = Grid[Row];
    const float H10 = Grid[Row + 1];
    const float H01 = Grid[Row + static_cast<std::size_t>(Side)];
    const float H11 = Grid[Row + static_cast<std::size_t>(Side) + 1];
    const float Top = H00 + static_cast<float>(TX) * (H10 - H00);
    const float Bottom = H01 + static_cast<float>(TX) * (H11 - H01);
    return Top + static_cast<float>(TY) * (Bottom - Top);
}

/// 液滴侵蚀（细节层）：固定 RNG，只在内部区活动。
void DropletErosion(FScratch& S, const FErosionParams& Params, std::uint64_t Seed) noexcept
{
    const std::int32_t Side = S.Side;
    const std::int32_t Halo = std::clamp(Params.HaloCells, 1, Side / 2 - 2);
    const std::int32_t Low = Halo;
    const std::int32_t High = Side - Halo; // 不含
    if (High - Low < 8 || Params.Droplets <= 0)
    {
        return;
    }

    const float CellCmF = static_cast<float>(Params.CellCm);
    const float ErodeLimit = static_cast<float>(Params.DropletErodeQ16) / static_cast<float>(Q16One);
    const float DepositRate = static_cast<float>(Params.DropletDepositQ16) / static_cast<float>(Q16One);
    const std::int32_t MaxSteps = std::max(4, Params.DropletSteps);
    const std::int32_t Span = High - Low;

    FRng Rng;
    Rng.State = Seed;

    for (std::int32_t Drop = 0; Drop < Params.Droplets; ++Drop)
    {
        double PX = static_cast<double>(Low) + static_cast<double>(Rng.NextUnit()) * static_cast<double>(Span);
        double PY = static_cast<double>(Low) + static_cast<double>(Rng.NextUnit()) * static_cast<double>(Span);
        float Sediment = 0.0f;
        float Speed = 1.0f;

        for (std::int32_t Step = 0; Step < MaxSteps; ++Step)
        {
            const std::int32_t IX = static_cast<std::int32_t>(std::floor(PX));
            const std::int32_t IY = static_cast<std::int32_t>(std::floor(PY));
            if (IX < Low || IY < Low || IX + 1 >= High || IY + 1 >= High)
            {
                break;
            }
            const float FX = static_cast<float>(PX - static_cast<double>(IX));
            const float FY = static_cast<float>(PY - static_cast<double>(IY));
            const auto Index00 = static_cast<std::size_t>(IY) * static_cast<std::size_t>(Side) + static_cast<std::size_t>(IX);
            const auto Index10 = Index00 + 1;
            const auto Index01 = Index00 + static_cast<std::size_t>(Side);
            const auto Index11 = Index01 + 1;
            const float H00 = S.Height[Index00];
            const float H10 = S.Height[Index10];
            const float H01 = S.Height[Index01];
            const float H11 = S.Height[Index11];

            const float Gx = (H10 - H00) * (1.0f - FY) + (H11 - H01) * FY;
            const float Gy = (H01 - H00) * (1.0f - FX) + (H11 - H10) * FX;
            const float Magnitude = std::sqrt(Gx * Gx + Gy * Gy);
            if (Magnitude < 1.0e-6f)
            {
                break;
            }

            const float DirX = -Gx / Magnitude;
            const float DirY = -Gy / Magnitude;
            const float StepCm = CellCmF * (0.5f + 0.5f * std::min(1.0f, Magnitude / 80.0f));
            const double NX = PX + static_cast<double>(DirX) * static_cast<double>(StepCm) / static_cast<double>(CellCmF);
            const double NY = PY + static_cast<double>(DirY) * static_cast<double>(StepCm) / static_cast<double>(CellCmF);
            const float HeightOld = H00 * (1.0f - FX) * (1.0f - FY) + H10 * FX * (1.0f - FY) +
                                    H01 * (1.0f - FX) * FY + H11 * FX * FY;
            const float HeightNew = SampleCellGrid(S.Height, Side, NX, NY);
            const float DropCm = HeightOld - HeightNew;
            if (DropCm <= 0.0f)
            {
                break; // 走到平地/上坡：停止（沉积在最后一步处理）
            }

            Speed = std::sqrt(std::max(0.0f, Speed * Speed + DropCm / CellCmF));
            const float Capacity = std::min(1.4f * Speed * DropCm, 12.0f);

            if (Sediment > Capacity)
            {
                const float Amount = std::min(Sediment - Capacity, DepositRate * DropCm);
                Sediment -= Amount;
                // 沉积在离开的格子里。
                S.Height[Index00] += Amount * (1.0f - FX) * (1.0f - FY);
                S.Height[Index10] += Amount * FX * (1.0f - FY);
                S.Height[Index01] += Amount * (1.0f - FX) * FY;
                S.Height[Index11] += Amount * FX * FY;
            }
            else
            {
                const float Amount = std::min(Capacity - Sediment, ErodeLimit * (0.25f + 0.75f * std::min(1.0f, Magnitude / 80.0f)));
                Sediment += Amount;
                S.Height[Index00] -= Amount * (1.0f - FX) * (1.0f - FY);
                S.Height[Index10] -= Amount * FX * (1.0f - FY);
                S.Height[Index01] -= Amount * (1.0f - FX) * FY;
                S.Height[Index11] -= Amount * FX * FY;
            }

            PX = NX;
            PY = NY;
        }
    }

    // 液滴只允许搬动物质，不应该把地形挖穿：夹一个下限。
    float Floor = std::numeric_limits<float>::max();
    for (std::int32_t Index = 0; Index < S.Cells; ++Index)
    {
        if (S.Height[static_cast<std::size_t>(Index)] > -2000.0f)
        {
            Floor = std::min(Floor, S.Height[static_cast<std::size_t>(Index)]);
        }
    }
    const float Minimum = std::min(0.0f, Floor) - 400.0f;
    for (std::int32_t Index = 0; Index < S.Cells; ++Index)
    {
        S.Height[static_cast<std::size_t>(Index)] = std::max(S.Height[static_cast<std::size_t>(Index)], Minimum);
    }
}

} // namespace

FStoredLayout MakeLayout(const FErosionParams& Params) noexcept
{
    FStoredLayout Layout;
    Layout.CellCm = std::clamp<std::int32_t>(Params.CellCm, 50, 4000);
    Layout.InteriorCells = std::clamp<std::int32_t>(Params.InteriorCells, 16, 4096);
    const std::int32_t Halo = std::clamp<std::int32_t>(Params.HaloCells, 1, 1024);
    Layout.MacroCells = Layout.InteriorCells + 2 * Halo;
    Layout.FadeCells = std::clamp<std::int32_t>(Params.FadeCells, 1, Halo);
    Layout.InteriorOrigin = Halo;
    Layout.StoredOrigin = Halo - Layout.FadeCells;
    Layout.StoredCells = Layout.InteriorCells + 2 * Layout.FadeCells;
    Layout.MacroSizeCm = Layout.InteriorCells * Layout.CellCm;
    return Layout;
}

std::int32_t TileIndexFromCm(double WorldCm, const FStoredLayout& Layout) noexcept
{
    if (Layout.MacroSizeCm <= 0)
    {
        return 0;
    }
    const double Quotient = std::floor(WorldCm / static_cast<double>(Layout.MacroSizeCm));
    if (Quotient <= static_cast<double>(std::numeric_limits<std::int32_t>::min()))
    {
        return std::numeric_limits<std::int32_t>::min();
    }
    if (Quotient >= static_cast<double>(std::numeric_limits<std::int32_t>::max()))
    {
        return std::numeric_limits<std::int32_t>::max();
    }
    return static_cast<std::int32_t>(Quotient);
}

void LocalGridPosition(
    double WorldXcm, double WorldYcm, std::int32_t TileX, std::int32_t TileY, const FStoredLayout& Layout,
    double& OutGridX, double& OutGridY) noexcept
{
    const double OriginX = static_cast<double>(TileX) * static_cast<double>(Layout.MacroSizeCm);
    const double OriginY = static_cast<double>(TileY) * static_cast<double>(Layout.MacroSizeCm);
    // 返回的是**宏块网格**坐标（0..MacroCells），不是内部区相对坐标：
    // 内部区从 InteriorOrigin（= Halo）格开始，存储区从 StoredOrigin 格开始。
    OutGridX = (WorldXcm - OriginX) / static_cast<double>(Layout.CellCm) - 0.5 +
               static_cast<double>(Layout.InteriorOrigin);
    OutGridY = (WorldYcm - OriginY) / static_cast<double>(Layout.CellCm) - 0.5 +
               static_cast<double>(Layout.InteriorOrigin);
}

bool BuildTile(
    const FErosionParams& Params,
    std::uint32_t Seed,
    std::int32_t TileX,
    std::int32_t TileY,
    const std::int32_t* UpliftCm,
    FErosionTile& Out)
{
    const auto Start = std::chrono::steady_clock::now();
    const FStoredLayout Layout = MakeLayout(Params);
    if (UpliftCm == nullptr || Layout.MacroCells <= 2 || Layout.StoredCells <= 0)
    {
        return false;
    }

    Out = FErosionTile{};
    Out.TileX = TileX;
    Out.TileY = TileY;
    Out.Layout = Layout;
    Out.ResidualCm.assign(
        static_cast<std::size_t>(Layout.StoredCells) * static_cast<std::size_t>(Layout.StoredCells), 0);
    Out.ChannelCm.assign(
        static_cast<std::size_t>(Layout.StoredCells) * static_cast<std::size_t>(Layout.StoredCells), 0);
    Out.SlopeCmPerTile.assign(
        static_cast<std::size_t>(Layout.StoredCells) * static_cast<std::size_t>(Layout.StoredCells), 0);
    if (Params.FlowExport > 0)
    {
        Out.FlowLogQ4.assign(
            static_cast<std::size_t>(Layout.StoredCells) * static_cast<std::size_t>(Layout.StoredCells), 0);
    }

    // 纯海域宏块：跳过全部迭代（抬升场处处≈0 时残差也恒为 0）。
    std::int32_t MaxUplift = 0;
    for (std::int32_t Index = 0; Index < Layout.MacroCells * Layout.MacroCells; ++Index)
    {
        MaxUplift = std::max(MaxUplift, UpliftCm[Index]);
    }
    if (MaxUplift <= std::max(0, Params.OceanSkipUpliftCm))
    {
        Out.bSkippedOcean = true;
        Out.Iterations = 0;
        const auto End = std::chrono::steady_clock::now();
        Out.BuildMilliseconds =
            std::chrono::duration<double, std::milli>(End - Start).count();
        return true;
    }

    const std::int32_t Side = Layout.MacroCells;
    const std::int32_t Cells = Side * Side;
    const std::int32_t Iterations = std::clamp<std::int32_t>(Params.Iterations, 0, 400);
    const float CellCmF = static_cast<float>(Layout.CellCm);
    const float K = static_cast<float>(Params.StreamPowerKQ16) / static_cast<float>(Q16One);
    const float M = static_cast<float>(Params.StreamPowerMQ16) / static_cast<float>(Q16One);
    const bool bUseSqrt = Params.StreamPowerMQ16 == 32768;
    const std::int32_t HillslopeInterval = std::max(1, Params.HillslopeInterval);
    const float HillslopeStrength = static_cast<float>(Params.HillslopeStrengthQ16) / static_cast<float>(Q16One);
    const float SlopeCap = static_cast<float>(Params.HillslopeSlopeCapQ16) / static_cast<float>(Q16One);
    const float SlopeFloorQ16 = static_cast<float>(Params.HillslopeSlopeFloorQ16) / static_cast<float>(Q16One);
    const float JitterCm = static_cast<float>(Params.FlowJitterCm);
    const std::uint32_t JitterSeed = static_cast<std::uint32_t>(MixSeed(Seed, TileX, TileY) ^ 0x5DEECE66ull);
    const float UpliftTotal = static_cast<float>(Params.UpliftScaleQ16) / static_cast<float>(Q16One);

    FScratch Scratch;
    Scratch.Resize(Side);
    std::vector<std::uint8_t> Mask(static_cast<std::size_t>(Cells), 0);
    std::int32_t D8Offsets[8] = {};
    for (std::int32_t Dir = 0; Dir < 8; ++Dir)
    {
        D8Offsets[Dir] = Dy8[Dir] * Side + Dx8[Dir];
    }

    std::vector<float> UpliftRate(static_cast<std::size_t>(Cells), 0.0f);
    const float PerIteration = Iterations > 0 ? UpliftTotal / static_cast<float>(Iterations) : 0.0f;
    for (std::int32_t Index = 0; Index < Cells; ++Index)
    {
        Scratch.Height[static_cast<std::size_t>(Index)] = static_cast<float>(UpliftCm[Index]);
        UpliftRate[static_cast<std::size_t>(Index)] = static_cast<float>(UpliftCm[Index]) * PerIteration;
    }

    const std::int32_t FlowInterval = std::clamp<std::int32_t>(Params.FlowInterval, 1, 64);
    const std::int32_t OpenTail = std::clamp<std::int32_t>(Params.OpenBoundaryIterations, 0, Iterations);
    const std::int32_t OpenFrom = Iterations - OpenTail;
    std::int32_t OrderCount = 0;
    for (std::int32_t Iteration = 0; Iteration < Iterations; ++Iteration)
    {
        // 汇流/填洼按 FlowInterval 重排一次；块内沿用同一拓扑（Receiver 不变，顺序仍是
        // 拓扑序，隐式解的 H[down] 一定已经更新过）。
        if (Iteration % FlowInterval == 0)
        {
            OrderCount = BuildFlow(Scratch, Mask.data(), D8Offsets, JitterCm, JitterSeed);
            AccumulateFlow(Scratch, OrderCount);
        }
        const bool bOpenBoundary = Iteration >= OpenFrom;
        StreamPowerStep(Scratch, OrderCount, UpliftRate, bUseSqrt, K, M, CellCmF,
                        static_cast<float>(Params.StreamChannelInitArea), bOpenBoundary);
        if ((Iteration + 1) % HillslopeInterval == 0)
        {
            HillslopeDiffuse(Scratch, HillslopeStrength, SlopeCap, SlopeFloorQ16, CellCmF);
        }
    }

    // 细节层：液滴侵蚀补小沟壑（固定 RNG = hash(seed, tile)）。
    if (Params.Droplets > 0)
    {
        DropletErosion(Scratch, Params, MixSeed(Seed, TileX, TileY));
    }

    // 迭代后的最后一次汇流：显式河道要用到最终面积，诊断也要真实汇流场。
    OrderCount = BuildFlow(Scratch, Mask.data(), D8Offsets, JitterCm, JitterSeed);
    AccumulateFlow(Scratch, OrderCount);

    // 显式河道：面积越大刻得越深（河床随 A 单调下降，不制造新洼地）。
    std::vector<float> Carve(static_cast<std::size_t>(Cells), 0.0f);
    const float DepressionMaskCm = static_cast<float>(std::max(0, Params.ChannelDepressionMaskCm));
    if (Params.ChannelDepthCm > 0)
    {
        const float AreaStart = static_cast<float>(std::max(2, Params.ChannelAreaStart));
        const float AreaFull = static_cast<float>(std::max<std::int32_t>(
            static_cast<std::int32_t>(AreaStart) + 2, Params.ChannelAreaFull));
        const float Depth = static_cast<float>(Params.ChannelDepthCm);
        const float LogStart = std::log(AreaStart);
        const float LogSpan = std::max(1.0e-3f, std::log(AreaFull) - LogStart);
        for (std::int32_t Y = 1; Y < Side - 1; ++Y)
        {
            for (std::int32_t X = 1; X < Side - 1; ++X)
            {
                const std::int32_t Cell = Y * Side + X;
                const auto CellIndex = static_cast<std::size_t>(Cell);
                const float Area = Scratch.Area[CellIndex];
                if (Area < AreaStart)
                {
                    continue;
                }
                // S49d v8：被填平的洼地/湖盆不是河道。那里汇流面积巨大（整个集水区都从
                // 同一个出口流走），整片下切会在 1 m 采样上变成三角形深坑 —— 这正是 v6
                // 排水图里那些孤立的红色三角块。跳过它们，河道才只剩真正的树枝状线。
                if (DepressionMaskCm > 0.0f &&
                    Scratch.Filled[CellIndex] - Scratch.Height[CellIndex] > DepressionMaskCm)
                {
                    continue;
                }
                const float T = std::clamp((std::log(Area) - LogStart) / LogSpan, 0.0f, 1.0f);
                Carve[CellIndex] = Depth * (0.35f + 0.65f * T);
            }
        }
        // 河道向两侧摊开成 V 形（中心 1，四邻 0.45，对角 0.15），避免 4 m 宽的方槽。
        for (std::int32_t Y = 1; Y < Side - 1; ++Y)
        {
            for (std::int32_t X = 1; X < Side - 1; ++X)
            {
                const std::int32_t Cell = Y * Side + X;
                const auto CellIndex = static_cast<std::size_t>(Cell);
                if (Carve[CellIndex] <= 0.0f)
                {
                    continue;
                }
                const float Value = Carve[CellIndex];
                for (std::int32_t K2 = 0; K2 < 8; ++K2)
                {
                    const std::int32_t NX = X + Dx8[K2];
                    const std::int32_t NY = Y + Dy8[K2];
                    const std::int32_t Neighbor = NY * Side + NX;
                    const float Factor = K2 < 4 ? 0.55f : 0.22f;
                    const float Candidate = Value * Factor;
                    if (Carve[static_cast<std::size_t>(Neighbor)] < Candidate)
                    {
                        Carve[static_cast<std::size_t>(Neighbor)] = Candidate;
                    }
                }
            }
        }
        for (std::int32_t Index = 0; Index < Cells; ++Index)
        {
            const float Value = Carve[static_cast<std::size_t>(Index)];
            if (Value > 0.0f)
            {
                Scratch.Height[static_cast<std::size_t>(Index)] -= Value;
            }
        }
    }

    // 刻蚀后的平滑：无条件（不设坡度上限）做几遍 0.5 强度的四邻均值。
    // 河道是 1 格宽的槽，直接留在 4 m 网格上会在 1 m 采样时变成「方块马赛克」；
    // 几遍均值把槽摊成 2–3 格宽的 V 形河谷，坡度也回到自然量级。
    for (std::int32_t Pass = 0; Pass < std::max(0, Params.ChannelSmoothPasses); ++Pass)
    {
        HillslopeDiffuse(Scratch, 0.5f, 0.0f, 1.0f, CellCmF);
    }

    // S49d v8：塌落松弛。放在下切之后 —— 河道刻蚀是最会造立壁的一步，压完它才算数。
    if (Params.TalusEnable > 0)
    {
        const double AngleRad = static_cast<double>(std::clamp(Params.TalusAngleDeg, 5, 85)) *
                                3.14159265358979323846 / 180.0;
        TalusRelax(Scratch, static_cast<float>(std::tan(AngleRad)),
                   static_cast<float>(Params.TalusStrengthQ16) / static_cast<float>(Q16One),
                   std::clamp(Params.TalusPasses, 0, 64), CellCmF);
    }

    // 残差 = 侵蚀后 − 抬升场；宏块外缘（光晕边）夹到 0，保证跨块淡化有干净端点。
    const std::int32_t StoredOrigin = Layout.StoredOrigin;
    const std::int32_t StoredCells = Layout.StoredCells;
    std::int32_t ChannelCells = 0;
    std::int32_t DepressionCells = 0;
    std::int32_t MinResidual = std::numeric_limits<std::int32_t>::max();
    std::int32_t MaxResidual = std::numeric_limits<std::int32_t>::min();
    std::int32_t MaxFlow = 0;
    for (std::int32_t Y = 0; Y < StoredCells; ++Y)
    {
        for (std::int32_t X = 0; X < StoredCells; ++X)
        {
            const std::int32_t MacroX = StoredOrigin + X;
            const std::int32_t MacroY = StoredOrigin + Y;
            const std::int32_t Cell = MacroY * Side + MacroX;
            const auto CellIndex = static_cast<std::size_t>(Cell);
            float Residual = Scratch.Height[CellIndex] - static_cast<float>(UpliftCm[Cell]);

            const std::int32_t Quantized = std::clamp(
                static_cast<std::int32_t>(std::lround(Residual)), -32000, 32000);
            Out.ResidualCm[static_cast<std::size_t>(Y) * static_cast<std::size_t>(StoredCells) +
                           static_cast<std::size_t>(X)] = static_cast<std::int16_t>(Quantized);

            const float CarveCm = Carve[CellIndex];
            const std::int32_t Channel = std::clamp(static_cast<std::int32_t>(std::lround(CarveCm)), 0, 255);
            Out.ChannelCm[static_cast<std::size_t>(Y) * static_cast<std::size_t>(StoredCells) +
                          static_cast<std::size_t>(X)] = static_cast<std::uint8_t>(Channel);

            // 侵蚀后坡度（cm per 1 m）：中心差分，边界退化为单侧差分。
            {
                const std::int32_t X0 = MacroX > 0 ? MacroX - 1 : MacroX;
                const std::int32_t X1 = MacroX < Side - 1 ? MacroX + 1 : MacroX;
                const std::int32_t Y0 = MacroY > 0 ? MacroY - 1 : MacroY;
                const std::int32_t Y1 = MacroY < Side - 1 ? MacroY + 1 : MacroY;
                const float SpanX = static_cast<float>(std::max(1, X1 - X0)) * CellCmF;
                const float SpanY = static_cast<float>(std::max(1, Y1 - Y0)) * CellCmF;
                const float Gx = (Scratch.Height[static_cast<std::size_t>(MacroY * Side + X1)] -
                                  Scratch.Height[static_cast<std::size_t>(MacroY * Side + X0)]) /
                                 SpanX;
                const float Gy = (Scratch.Height[static_cast<std::size_t>(Y1 * Side + MacroX)] -
                                  Scratch.Height[static_cast<std::size_t>(Y0 * Side + MacroX)]) /
                                 SpanY;
                const float SlopeCmPerM = std::sqrt(Gx * Gx + Gy * Gy) * 100.0f;
                Out.SlopeCmPerTile[static_cast<std::size_t>(Y) * static_cast<std::size_t>(StoredCells) +
                                   static_cast<std::size_t>(X)] = static_cast<std::uint16_t>(
                    std::clamp(static_cast<std::int32_t>(std::lround(SlopeCmPerM)), 0, 65535));
            }
            if (Channel > 20)
            {
                ++ChannelCells;
            }

            // S49d v8：4 m 汇流栅格（对数编码）。存「被填平之前的汇流面积」，
            // 采样侧按阈值判河道，不从 1 m 高度图反推 D8。
            if (!Out.FlowLogQ4.empty())
            {
                const auto FlowIndex =
                    static_cast<std::size_t>(Y) * static_cast<std::size_t>(StoredCells) +
                    static_cast<std::size_t>(X);
                const std::uint8_t Encoded = EncodeFlowLogQ4(Scratch.Area[CellIndex]);
                Out.FlowLogQ4[FlowIndex] = Encoded;
                const std::int32_t CellsOfArea = static_cast<std::int32_t>(std::lround(Scratch.Area[CellIndex]));
                MaxFlow = std::max(MaxFlow, CellsOfArea);
            }

            // 洼地：填洼后比实际高 40 cm 以上（湖盆候选，诊断用）。
            if (Scratch.Filled[CellIndex] - Scratch.Height[CellIndex] > 40.0f)
            {
                ++DepressionCells;
            }

            MinResidual = std::min(MinResidual, Quantized);
            MaxResidual = std::max(MaxResidual, Quantized);
        }
    }

    Out.MinResidualCm = MinResidual == std::numeric_limits<std::int32_t>::max() ? 0 : MinResidual;
    Out.MaxResidualCm = MaxResidual == std::numeric_limits<std::int32_t>::min() ? 0 : MaxResidual;
    Out.MaxFlowCells = MaxFlow;
    Out.ChannelCells = ChannelCells;
    Out.DepressionCells = DepressionCells;
    Out.Iterations = Iterations;
    Out.bSkippedOcean = false;

    const auto End = std::chrono::steady_clock::now();
    Out.BuildMilliseconds = std::chrono::duration<double, std::milli>(End - Start).count();
    return true;
}

/// Catmull-Rom 三次插值的一维核。
float CatmullRom(float P0, float P1, float P2, float P3, float T) noexcept
{
    const float T2 = T * T;
    const float T3 = T2 * T;
    return P1 + 0.5f * T * (P2 - P0) +
           T2 * (P0 - 2.5f * P1 + 2.0f * P2 - 0.5f * P3) +
           T3 * (-0.5f * P0 + 1.5f * P1 - 1.5f * P2 + 0.5f * P3);
}

/// 采样残差：双三次（Catmull-Rom）。用双三次而不是双线性是有原因的：
/// 4 m 网格双线性的梯度在格边界上不连续，1 m 采样渲染时会出现 4 m 见方的刻面
/// （顶点法线在格内是常量）。双三次是 C1 的，渲染出来的坡面是连续的。
float SampleResidual(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept
{
    const FStoredLayout& Layout = Tile.Layout;
    const std::int32_t StoredCells = Layout.StoredCells;
    if (StoredCells <= 3 || Tile.ResidualCm.empty())
    {
        return 0.0f;
    }
    double GridX = 0.0;
    double GridY = 0.0;
    LocalGridPosition(WorldXcm, WorldYcm, Tile.TileX, Tile.TileY, Layout, GridX, GridY);
    GridX -= static_cast<double>(Layout.StoredOrigin);
    GridY -= static_cast<double>(Layout.StoredOrigin);
    const double ClampedX = std::clamp(GridX, 0.0, static_cast<double>(StoredCells - 2));
    const double ClampedY = std::clamp(GridY, 0.0, static_cast<double>(StoredCells - 2));
    const std::int32_t IX = static_cast<std::int32_t>(std::floor(ClampedX));
    const std::int32_t IY = static_cast<std::int32_t>(std::floor(ClampedY));
    const float TX = static_cast<float>(ClampedX - static_cast<double>(IX));
    const float TY = static_cast<float>(ClampedY - static_cast<double>(IY));

    const std::int32_t X0 = IX > 0 ? IX - 1 : 0;
    const std::int32_t X1 = IX;
    const std::int32_t X2 = IX + 1;
    const std::int32_t X3 = IX + 2 < StoredCells ? IX + 2 : StoredCells - 1;
    const std::int32_t Y0 = IY > 0 ? IY - 1 : 0;
    const std::int32_t Y1 = IY;
    const std::int32_t Y2 = IY + 1;
    const std::int32_t Y3 = IY + 2 < StoredCells ? IY + 2 : StoredCells - 1;
    const auto Index = [StoredCells](std::int32_t X, std::int32_t Y) noexcept
    {
        return static_cast<std::size_t>(Y) * static_cast<std::size_t>(StoredCells) +
               static_cast<std::size_t>(X);
    };
    const std::int16_t* const Values = Tile.ResidualCm.data();
    float Rows[4];
    const std::int32_t Xs[4] = {X0, X1, X2, X3};
    const std::int32_t Ys[4] = {Y0, Y1, Y2, Y3};
    for (std::int32_t Row = 0; Row < 4; ++Row)
    {
        Rows[Row] = CatmullRom(static_cast<float>(Values[Index(Xs[0], Ys[Row])]),
                               static_cast<float>(Values[Index(Xs[1], Ys[Row])]),
                               static_cast<float>(Values[Index(Xs[2], Ys[Row])]),
                               static_cast<float>(Values[Index(Xs[3], Ys[Row])]), TX);
    }
    return CatmullRom(Rows[0], Rows[1], Rows[2], Rows[3], TY);
}

float SampleChannel(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept
{
    const FStoredLayout& Layout = Tile.Layout;
    const std::int32_t StoredCells = Layout.StoredCells;
    if (StoredCells <= 1 || Tile.ChannelCm.empty())
    {
        return 0.0f;
    }
    double GridX = 0.0;
    double GridY = 0.0;
    LocalGridPosition(WorldXcm, WorldYcm, Tile.TileX, Tile.TileY, Layout, GridX, GridY);
    GridX -= static_cast<double>(Layout.StoredOrigin);
    GridY -= static_cast<double>(Layout.StoredOrigin);
    const double ClampedX = std::clamp(GridX, 0.0, static_cast<double>(StoredCells - 2));
    const double ClampedY = std::clamp(GridY, 0.0, static_cast<double>(StoredCells - 2));
    const std::int32_t IX = static_cast<std::int32_t>(std::floor(ClampedX));
    const std::int32_t IY = static_cast<std::int32_t>(std::floor(ClampedY));
    const float TX = static_cast<float>(ClampedX - static_cast<double>(IX));
    const float TY = static_cast<float>(ClampedY - static_cast<double>(IY));
    const auto Row = static_cast<std::size_t>(IY) * static_cast<std::size_t>(StoredCells) +
                     static_cast<std::size_t>(IX);
    const float H00 = static_cast<float>(Tile.ChannelCm[Row]);
    const float H10 = static_cast<float>(Tile.ChannelCm[Row + 1]);
    const float H01 = static_cast<float>(Tile.ChannelCm[Row + static_cast<std::size_t>(StoredCells)]);
    const float H11 = static_cast<float>(
        Tile.ChannelCm[Row + static_cast<std::size_t>(StoredCells) + 1]);
    const float Top = H00 + TX * (H10 - H00);
    const float Bottom = H01 + TX * (H11 - H01);
    return Top + TY * (Bottom - Top);
}

float SampleSlopeCmPerTile(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept
{
    const FStoredLayout& Layout = Tile.Layout;
    const std::int32_t StoredCells = Layout.StoredCells;
    if (StoredCells <= 1 || Tile.SlopeCmPerTile.empty())
    {
        return 0.0f;
    }
    double GridX = 0.0;
    double GridY = 0.0;
    LocalGridPosition(WorldXcm, WorldYcm, Tile.TileX, Tile.TileY, Layout, GridX, GridY);
    GridX -= static_cast<double>(Layout.StoredOrigin);
    GridY -= static_cast<double>(Layout.StoredOrigin);
    const double ClampedX = std::clamp(GridX, 0.0, static_cast<double>(StoredCells - 2));
    const double ClampedY = std::clamp(GridY, 0.0, static_cast<double>(StoredCells - 2));
    const std::int32_t IX = static_cast<std::int32_t>(std::floor(ClampedX));
    const std::int32_t IY = static_cast<std::int32_t>(std::floor(ClampedY));
    const float TX = static_cast<float>(ClampedX - static_cast<double>(IX));
    const float TY = static_cast<float>(ClampedY - static_cast<double>(IY));
    const auto Row = static_cast<std::size_t>(IY) * static_cast<std::size_t>(StoredCells) +
                     static_cast<std::size_t>(IX);
    const float H00 = static_cast<float>(Tile.SlopeCmPerTile[Row]);
    const float H10 = static_cast<float>(Tile.SlopeCmPerTile[Row + 1]);
    const float H01 = static_cast<float>(Tile.SlopeCmPerTile[Row + static_cast<std::size_t>(StoredCells)]);
    const float H11 = static_cast<float>(
        Tile.SlopeCmPerTile[Row + static_cast<std::size_t>(StoredCells) + 1]);
    const float Top = H00 + TX * (H10 - H00);
    const float Bottom = H01 + TX * (H11 - H01);
    return Top + TY * (Bottom - Top);
}

void SampleResidualGradient(
    const FErosionTile& Tile, double WorldXcm, double WorldYcm, float& OutGx, float& OutGy) noexcept
{
    const double Step = static_cast<double>(Tile.Layout.CellCm);
    const float Left = SampleResidual(Tile, WorldXcm - Step, WorldYcm);
    const float Right = SampleResidual(Tile, WorldXcm + Step, WorldYcm);
    const float Down = SampleResidual(Tile, WorldXcm, WorldYcm - Step);
    const float Up = SampleResidual(Tile, WorldXcm, WorldYcm + Step);
    const float Scale = 1.0f / static_cast<float>(2.0 * Step);
    OutGx = (Right - Left) * Scale;
    OutGy = (Up - Down) * Scale;
}

std::uint8_t EncodeFlowLogQ4(double AreaCells) noexcept
{
    // S49e：0 必须且只能表示「没有数据」（宏块缺失/海域跳过）。汇流面积 >= 1 格（本格
    // 自身）的格子一律编成 >= 1 —— 否则分水岭上那些「面积正好 1 格」的格子会和
    // 「没有数据」混成同一个 0，采样侧（E4 的水面）没法区分「这里没河」和「这里没块」。
    if (!(AreaCells > 0.5))
    {
        return 0;
    }
    const double Log = std::log2(AreaCells) * 8.0;
    if (Log >= 255.0)
    {
        return 255;
    }
    return static_cast<std::uint8_t>(std::max<std::int32_t>(1, std::lround(Log)));
}

double DecodeFlowLogQ4(std::uint8_t Encoded) noexcept
{
    if (Encoded == 0)
    {
        return 0.0;
    }
    return std::exp2(static_cast<double>(Encoded) / 8.0);
}

float SampleFlowAccumulation(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept
{
    const FStoredLayout& Layout = Tile.Layout;
    const std::int32_t StoredCells = Layout.StoredCells;
    if (StoredCells <= 1 || Tile.FlowLogQ4.empty())
    {
        return 0.0f;
    }
    double GridX = 0.0;
    double GridY = 0.0;
    LocalGridPosition(WorldXcm, WorldYcm, Tile.TileX, Tile.TileY, Layout, GridX, GridY);
    GridX -= static_cast<double>(Layout.StoredOrigin);
    GridY -= static_cast<double>(Layout.StoredOrigin);
    const double ClampedX = std::clamp(GridX, 0.0, static_cast<double>(StoredCells - 2));
    const double ClampedY = std::clamp(GridY, 0.0, static_cast<double>(StoredCells - 2));
    const std::int32_t IX = static_cast<std::int32_t>(std::floor(ClampedX));
    const std::int32_t IY = static_cast<std::int32_t>(std::floor(ClampedY));
    const float TX = static_cast<float>(ClampedX - static_cast<double>(IX));
    const float TY = static_cast<float>(ClampedY - static_cast<double>(IY));
    const auto Row = static_cast<std::size_t>(IY) * static_cast<std::size_t>(StoredCells) +
                     static_cast<std::size_t>(IX);
    const float H00 = static_cast<float>(DecodeFlowLogQ4(Tile.FlowLogQ4[Row]));
    const float H10 = static_cast<float>(DecodeFlowLogQ4(Tile.FlowLogQ4[Row + 1]));
    const float H01 = static_cast<float>(
        DecodeFlowLogQ4(Tile.FlowLogQ4[Row + static_cast<std::size_t>(StoredCells)]));
    const float H11 = static_cast<float>(
        DecodeFlowLogQ4(Tile.FlowLogQ4[Row + static_cast<std::size_t>(StoredCells) + 1]));
    const float Top = H00 + TX * (H10 - H00);
    const float Bottom = H01 + TX * (H11 - H01);
    return Top + TY * (Bottom - Top);
}

} // namespace World::WorldGen::Erosion
