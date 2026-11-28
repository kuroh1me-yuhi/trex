// world - S13.3 管道物流网络（引擎无关）。
//
// 决策（game/15 管道物流.md）：物流从「传送带 + 逐件物品」改为「管道 + 流量模拟」。
// 管道内不保存逐件物品，也不参与逐件渲染；只保存「节点缓冲的整数件数」。
//
// 模型：
//   - 节点 = 1×1 的管道地块。节点种类：接头 Joint / 机器接口 MachinePort / 泵 Pump；
//       Joint      ：普通管段，朝 Rotation 方向把物品推向下一根管道；
//       MachinePort：朝向格是机器的管道端点（机器通过 loader/unloader 机械臂与它交换）；
//       Pump       ：压力源，同一管道连通分量内所有节点流量翻倍（Phase 1 不做压力损失细节）。
//   - 边 = 一根管道节点 → 它朝向的下一根管道节点。每条边保留名义流量（FlowPerSecond）。
//   - 流量：tier1/2/3 = 10/20/40 件/秒；10 tick/s ⇒ 每 tick 1/2/4 件（整数，无浮点累计）。
//     泵网络 ×2（Phase 1 的「压力」定义）；节点容量 4 件（泵 8 件）。
//   - 每 tick 按「下游优先」顺序推进（和传送带一致），下游满则本 tick 不推（回压），
//     上游物品留在自己的节点里；机械臂放不进就保持手持（不吞件）。
//   - 一个节点只存一种物品（Phase 1 不做多物品/流体混合）；空节点接收任意物品。
//   - 分流器/合流器是 Machine 实体（S12 数据 kind=belt），在 Flow.cpp 里作为管道接头
//     复用「轮询 + 回压」规则（1 进 3 出 / 3 进 1 出）。
//   - 确定性与守恒：全整数、固定顺序、同命令序列 → 同校验和；转移只搬已有物品。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/Machine.h"
#include "FactorySim/Core/Sim/PowerGrid.h"
#include "FactorySim/Core/Sim/Random.h"

#include <array>
#include <cstdint>
#include <vector>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::Sim
{

inline constexpr std::uint8_t PipeDirections = 4;
inline constexpr std::uint8_t PipeTiers = 3;
inline constexpr std::uint16_t PipeJointCapacity = 4;
inline constexpr std::uint16_t PipePumpCapacity = 8;
/// 压力倍数：1 = 无泵（普通管段），2 = 连通分量里有泵（Phase 1 的「压力」）。
inline constexpr std::uint8_t PipeMaxPressure = 2;

/// 管道节点种类（由 DefId + 朝向格是否有机器推导，Rebuild 时缓存）。
enum class PipeNodeKind : std::uint8_t
{
    Joint = 0,       // 接头
    MachinePort = 1, // 机器接口
    Pump = 2,        // 泵
};

FACTORYSIM_API const char* PipeNodeKindKey(PipeNodeKind Kind) noexcept;

/// 一根管道地块。Count/ItemId 是「节点里还有多少件、什么物品」；不保存逐件位置。
struct FACTORYSIM_API PipeNode
{
    EntityId Id = InvalidEntityId;
    bool bAlive = false;
    std::uint16_t DefId = Data::InvalidId; // Data::MachineDef（kind=pipe）
    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::uint8_t Rotation = 0; // 0..3 流向
    std::uint8_t Tier = 1;     // 1..3

    std::uint16_t FlowPerSecond = 0; // 数据表名义流量（10/20/40）
    std::uint16_t Capacity = PipeJointCapacity;
    PipeNodeKind Kind = PipeNodeKind::Joint;
    std::uint8_t Pressure = 1;    // 1 或 2（泵网络）
    std::uint8_t FlowPerTick = 0; // 有效流量：名义/10 × Pressure

    std::uint16_t Count = 0;
    std::uint16_t ItemId = Data::InvalidId; // 空节点 = InvalidId

    // 运行期统计/缓存（不存档、不参与校验和）
    std::uint32_t Transferred = 0;
    std::uint32_t OutEdge = InvalidEntityId;

    bool IsEmpty() const noexcept
    {
        return Count == 0;
    }
    bool IsFull() const noexcept
    {
        return Count >= Capacity;
    }
    /// 空节点接收任意物品；非空节点只接收同种物品。
    bool AcceptsItem(std::uint16_t InItemId) const noexcept
    {
        return InItemId != Data::InvalidId && Count < Capacity &&
               (Count == 0 || ItemId == InItemId);
    }
};

/// 一根管段连接：From 节点 → To 节点（相邻、From 朝向 To）。
struct FACTORYSIM_API PipeEdge
{
    EntityId From = InvalidEntityId;
    EntityId To = InvalidEntityId;
    std::uint16_t FlowPerSecond = 0;

    // 统计/调试（不存档、不参与校验和）
    std::uint32_t Transfers = 0;
};

/// 管道网络：节点数组（下标即 EntityId，拆除后槽位保留）+ 派生边 + 每 tick 推进。
class FACTORYSIM_API PipeNetwork
{
public:
    /// 清空世界（Reset/读档前）。
    void Clear();

    // ---- 建造 / 拆除 ----
    /// 新增一根管道；DefId 必须是 kind=pipe 的数据定义。返回槽位下标。
    std::uint32_t AddNode(std::uint16_t DefId, std::int32_t X, std::int32_t Y,
                          std::uint8_t Rotation);
    /// 拆除（槽位保留，bAlive=false）。
    void RemoveNode(std::uint32_t Slot);
    /// 结构变脏：下一次 SimWorld::Step 开头 Rebuild。
    void MarkDirty() noexcept
    {
        bDirty = true;
    }
    bool IsDirty() const noexcept
    {
        return bDirty;
    }
    void ClearDirty() noexcept
    {
        bDirty = false;
    }

    /// 重建边、节点种类、压力、每 tick 顺序。MachineTiles 用于判定机器接口。
    void Rebuild(const MachineTileIndex& MachineTiles);

    // ---- 每 tick 推进 ----
    /// 下游优先地把节点缓冲推进到下一根管道；返回本 tick 管道→管道转移的件数。
    /// 回压：下游满 / 物品不匹配时不动（上游暂停，物品留在自己节点）。
    std::uint32_t Tick();

    // ---- 查询 ----
    std::uint32_t NodeSlotAt(std::int32_t X, std::int32_t Y) const noexcept;
    const PipeNode* FindAt(std::int32_t X, std::int32_t Y) const noexcept;
    PipeNode* FindAtMutable(std::int32_t X, std::int32_t Y) noexcept;
    const PipeNode* FindBySlot(std::uint32_t Slot) const noexcept;
    std::uint32_t AliveCount() const noexcept;
    std::uint32_t TotalItems() const noexcept;
    /// 全部存活节点的 Count 之和（读档校验/测试用）。
    std::uint32_t TotalCapacity() const noexcept;

    const std::vector<PipeNode>& Nodes() const noexcept
    {
        return NodesData;
    }
    const std::vector<PipeEdge>& Edges() const noexcept
    {
        return EdgesData;
    }
    const std::vector<std::uint32_t>& TickOrder() const noexcept
    {
        return TickOrderData;
    }

    // ---- 机械臂 / 接头接口（1 件粒度，0.5 s/件由机械臂状态机决定）----
    bool CanPush(std::int32_t X, std::int32_t Y, std::uint16_t ItemId) const noexcept;
    bool Push(std::int32_t X, std::int32_t Y, std::uint16_t ItemId) noexcept;
    bool CanTake(std::int32_t X, std::int32_t Y) const noexcept;
    bool Take(std::int32_t X, std::int32_t Y, std::uint16_t& OutItemId) noexcept;

    /// 读档：直接替换节点数组（构造 Edges/索引由 Rebuild 负责）。
    void SetNodes(std::vector<PipeNode> InNodes);

    /// 网络状态校验和：覆盖存活节点的类型/朝向/缓冲/种类与边拓扑。
    std::uint64_t Checksum() const noexcept;

private:
    void IndexNode(std::uint32_t Slot);
    void UnindexNode(std::uint32_t Slot);
    void ApplyDataDefaults(PipeNode& Node) const;

    std::vector<PipeNode> NodesData;
    std::vector<PipeEdge> EdgesData;
    std::vector<std::uint32_t> TickOrderData;
    MachineTileIndex TileIndex; // 地块 → 节点槽位
    bool bDirty = true;
};

} // namespace World::Sim
