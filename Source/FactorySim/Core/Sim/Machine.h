// world - 机器（S3，引擎无关）。
//
// 一台机器不是 Actor，不每帧 Tick：它是 SimWorld 数组里的一条纯数据结构，
// 由 10 Hz 固定步长推进。所有数量、进度、电量都是整数。
//
// 机器种类（Data::MachineKind）在 S3 的行为：
//   - Smelter / Assembler / Crusher / Foundry / Chemical：跑配方（RecipeId + Progress）；
//   - Miner：按 MiningTicksPerItem 产出 OutputItemId；
//   - Lab：消耗研究包产出研究点（交给 SimWorld 的科技状态）；
//   - Generator：烧燃料发电（燃料逻辑在 PowerGrid 阶段调用 TickGeneratorFuel）；
//   - Inserter：机械臂状态机（逻辑在 Inserter.cpp，本结构只存状态）；
//   - Chest：32 格存储（Inserter/命令取放）；
//   - PowerPole / Wall / Turret / StorageTank：S3 只占位，不模拟战斗/流体。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Generated/DataTables.h"

#include <array>
#include <cstdint>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::Sim
{

/// S3 的实体句柄 = 在对应数组里的槽位下标；拆除后槽位保留（不死复用），
/// 因此同一次运行里句柄稳定，存档也能原样恢复（见 API.md）。
using EntityId = std::uint32_t;
inline constexpr EntityId InvalidEntityId = 0xFFFFFFFFu;

/// 一台机器的输入/输出缓冲最多 4 种物品（与配方上限一致）。
inline constexpr std::uint8_t MaxBufferTypes = 4;
/// 每种物品在输入/输出缓冲里的上限（防止命令灌爆；不参与配方判定）。
inline constexpr std::uint16_t MaxBufferCount = 2000;
/// 箱子格数（Data::MachineDef::StorageSlots 当前也是 32）。
inline constexpr std::uint8_t MaxChestSlots = 32;

struct FACTORYSIM_API ItemStack
{
    std::uint16_t ItemId = Data::InvalidId;
    std::uint16_t Count = 0;

    friend constexpr bool operator==(const ItemStack&, const ItemStack&) = default;
};

/// 机器停机原因。UI 直接显示这个枚举；Running 表示本 tick 在推进。
enum class MachineStatus : std::uint8_t
{
    Idle = 0,       // 合法但无事可做（箱子/供电塔/墙等）
    Running = 1,    // 正在工作
    NoRecipe = 2,   // 没有配方（或配方被清空）
    NoPower = 3,    // 未被供电塔覆盖或发电不足
    MissingInput = 4,
    OutputFull = 5,
    NoFuel = 6,     // 发电机没燃料
    Blocked = 7,    // 机械臂取不到 / 放不下
    Disabled = 8,   // 配方与机器类型不匹配
};

FACTORYSIM_API const char* MachineStatusKey(MachineStatus Status) noexcept;

/// 按 Id 直接查表（生成表 Id 连续，先走 O(1) 快路径，再退回线性查找）。
inline const Data::ItemDef* LookupItem(std::uint16_t Id) noexcept
{
    if (Id < Data::Items.size() && Data::Items[Id].Id == Id)
    {
        return &Data::Items[Id];
    }
    return Data::FindItemDef(Id);
}

inline const Data::MachineDef* LookupMachine(std::uint16_t Id) noexcept
{
    if (Id < Data::Machines.size() && Data::Machines[Id].Id == Id)
    {
        return &Data::Machines[Id];
    }
    return Data::FindMachineDef(Id);
}

inline const Data::RecipeDef* LookupRecipe(std::uint16_t Id) noexcept
{
    if (Id < Data::Recipes.size() && Data::Recipes[Id].Id == Id)
    {
        return &Data::Recipes[Id];
    }
    return Data::FindRecipeDef(Id);
}

inline const Data::TechDef* LookupTech(std::uint16_t Id) noexcept
{
    if (Id < Data::Techs.size() && Data::Techs[Id].Id == Id)
    {
        return &Data::Techs[Id];
    }
    return Data::FindTechDef(Id);
}

/// 机器 tick 的产出统计；SimWorld 把它累加到全局统计里。
struct MachineTickOutcome
{
    std::int32_t ItemsProduced = 0;
    std::int32_t ItemsConsumed = 0;
    std::uint32_t ResearchPoints = 0;
};

struct Machine;

/// S7 采矿接入：可选的矿脉储量提供者（接口钩子，S3 默认不安装）。
///
/// S3 的采矿机只按 `MiningTicksPerItem` 无限产出，不查 S2 矿脉储量（见 API.md §9）。
/// S7 的 `FOreField` 实现本接口后，采矿机在**即将产出一件**时向它要 1 件矿石：
///   - 返回 true：允许产出（提供者负责扣储量）；
///   - 返回 false：矿脉耗尽，本 tick 不推进进度，`Status = MissingInput`。
/// `SimWorld` 不安装提供者时（S3/S4/S5/S6 的测试与基准）行为与原来逐位一致。
class FACTORYSIM_API IMinerOreProvider
{
public:
    virtual ~IMinerOreProvider() = default;

    /// 采矿机即将产出 1 件时调用；返回 false 表示没有可采矿石。
    virtual bool ConsumeMinerOre(const Machine& Miner) = 0;
};

/// 流量控制机器（S12）：数据表里仍是 kind=belt 的 1×1 衍生件，
/// 但运行期是 Machine 实体（不进 BeltData），DefId 决定行为：
///   - splitter：1 进 3 出（背后进，前/右/左出），轮询分配；
///   - merger  ：3 进 1 出（背后/右/左进，前方出），输入公平轮询。
FACTORYSIM_API bool IsFlowControlMachineDef(const Data::MachineDef& Def) noexcept;
FACTORYSIM_API bool IsFlowControlMachineDefId(std::uint16_t DefId) noexcept;

struct FACTORYSIM_API Machine
{
    // ---- 身份与摆放 ----
    EntityId Id = InvalidEntityId;
    bool bAlive = false;
    std::uint16_t DefId = Data::InvalidId;
    std::uint16_t RecipeId = Data::InvalidId;
    std::int32_t X = 0; // 脚点（最小角）全局地块坐标
    std::int32_t Y = 0;
    std::uint8_t Rotation = 0; // 0..3，奇数旋转交换宽高

    // ---- 由 MachineDef 缓存（Configure 填充，读档时重新计算）----
    std::uint8_t Width = 1;
    std::uint8_t Height = 1;
    Data::MachineKind Kind = Data::MachineKind::Wall;
    std::int32_t ConsumeKw = 0;
    std::int32_t ProduceKw = 0;
    std::uint8_t SupplyRadius = 0;
    std::int32_t CraftSpeedPercent = 0;
    std::uint8_t TicksPerSwing = 0;
    std::int32_t MiningTicksPerItem = 0;
    std::uint8_t LabTicksPerCycle = 0;
    std::uint8_t LabPacksPerCycle = 0;
    std::int32_t LabPointsPerCycle = 0;
    std::uint8_t FuelItemCount = 0;
    std::array<std::uint16_t, Data::MaxMachineFuels> FuelItems{Data::InvalidId, Data::InvalidId};
    std::int32_t TicksPerFuelUnit = 0;

    // ---- 运行期状态（存档必须保存）----
    MachineStatus Status = MachineStatus::Idle;
    std::uint8_t SupplyPercent = 0; // 当前电网给这台机器的供电百分比 0..100
    std::int32_t Progress = 0;      // 百分比-ticks：100 = 一个满速 tick
    std::int32_t Duration = 0;      // 本期总进度：Recipe.TimeTicks * 100
    std::uint16_t OutputItemId = Data::InvalidId; // 采矿机产物

    std::uint8_t InputCount = 0;
    std::array<ItemStack, MaxBufferTypes> Input{};
    std::uint8_t OutputCount = 0;
    std::array<ItemStack, MaxBufferTypes> Output{};
    std::uint8_t StorageCount = 0;
    std::array<ItemStack, MaxChestSlots> Storage{}; // 箱子；Input/Output 不混用

    std::int32_t FuelTicks = 0; // 当前燃料还能烧几个 tick
    bool bFuelActive = false;   // 本 tick 是否在发电

    // ---- 机械臂状态（Kind == Inserter 时有效）----
    std::uint8_t SwingPhase = 0; // 0=待取，1=送向目标，2=空手返回
    std::uint8_t SwingProgress = 0;
    std::uint16_t HeldItem = Data::InvalidId;
    std::uint16_t HeldCount = 0;

    /// 从 MachineDef 填缓存字段并清空运行期状态；保留 Id/X/Y/Rotation。
    void Configure(std::uint16_t InDefId, std::uint8_t InRotation) noexcept;

    std::int32_t EffectiveWidth() const noexcept;
    std::int32_t EffectiveHeight() const noexcept;
    bool CoversTile(std::int32_t TileX, std::int32_t TileY) const noexcept;

    bool IsPowerNode() const noexcept;
    bool IsInserter() const noexcept
    {
        return Kind == Data::MachineKind::Inserter;
    }
    bool IsGenerator() const noexcept
    {
        return Kind == Data::MachineKind::Generator;
    }
    bool IsPowerPole() const noexcept
    {
        return Kind == Data::MachineKind::PowerPole;
    }
    bool IsChest() const noexcept
    {
        return Kind == Data::MachineKind::Chest;
    }
    bool IsMiner() const noexcept
    {
        return Kind == Data::MachineKind::Miner;
    }
    /// S12：分流器 / 合流器（数据 kind 仍是 belt，运行期是 1×1 机器实体）。
    bool IsFlowControl() const noexcept
    {
        return Kind == Data::MachineKind::Belt && IsFlowControlMachineDefId(DefId);
    }
    bool IsSplitter() const noexcept;
    bool IsMerger() const noexcept;
    bool IsLab() const noexcept
    {
        return Kind == Data::MachineKind::Lab;
    }
    bool IsCrafter() const noexcept;

    /// 配方的 Stations 里是否有这台机器的 DefId（HandStation 不算机器工位）。
    bool RecipeFits(const Data::RecipeDef& Recipe) const noexcept;

    // ---- 输入缓冲 ----
    std::int32_t InputCountOf(std::uint16_t ItemId) const noexcept;
    std::int32_t OutputCountOf(std::uint16_t ItemId) const noexcept;
    bool HasInputs(const Data::RecipeDef& Recipe) const noexcept;
    /// 扣掉配方输入，返回实际扣掉的总件数。
    std::int32_t ConsumeInputs(const Data::RecipeDef& Recipe) noexcept;
    bool CanStoreOutputs(const Data::RecipeDef& Recipe) const noexcept;
    /// 加配方产出，返回实际加入的总件数。
    std::int32_t AddOutputs(const Data::RecipeDef& Recipe) noexcept;

    /// 往输入缓冲加物品（喂料/装燃料），返回实际加入件数。
    std::int32_t AddInputItem(std::uint16_t ItemId, std::int32_t Count) noexcept;
    /// 箱子存物品（按 ItemDef.StackSize 分格），返回实际存进件数。
    std::int32_t StoreItem(std::uint16_t ItemId, std::int32_t Count) noexcept;
    /// 从箱子任意一格取 1 件；空箱返回 false。
    bool TakeStoredItem(std::uint16_t& OutItemId) noexcept;
    /// 从输出缓冲取 1 件（先取靠前格）；空返回 false。
    bool TakeOutputItem(std::uint16_t& OutItemId) noexcept;
    /// 从输入缓冲扣 1 件指定物品；没有返回 false。
    bool TakeInputItem(std::uint16_t ItemId) noexcept;

    // ---- S12：T2 速度倍率的整数口径 ----
    /// 当前有效速度（百分比-ticks/tick）：max(1, CraftSpeedPercent * SupplyPercent / 100)。
    /// T1=100，T2=200，精炼厂=150；全部整数，Progress 直接累加这个值，没有浮点累计误差。
    std::int32_t EffectiveSpeedPercent() const noexcept;
    /// 本配方在当前速度下还需要的 tick 数（向上取整；0 = 已完成/没有配方）。
    /// 只用于 UI/日志/测试，不参与模拟。
    std::int32_t EstimatedTicksRemaining() const noexcept;

    // ---- 每 tick 行为（由 SimWorld::TickMachines 调用）----
    MachineTickOutcome TickCrafting(const Data::RecipeDef& Recipe, std::uint8_t SupplyPercentValue) noexcept;
    /// OreProvider = nullptr 时保持 S3 的无限产出语义（默认参数保证旧调用点不变）。
    MachineTickOutcome TickMiner(std::uint8_t SupplyPercentValue,
                                 IMinerOreProvider* OreProvider = nullptr) noexcept;
    MachineTickOutcome TickLab(std::uint8_t SupplyPercentValue) noexcept;

    /// 发电机燃料：有存货就烧一格。返回本 tick 是否有电。
    bool TickGeneratorFuel() noexcept;

    /// 拆除/读档前清空运行期状态（保留 Id）。
    void ClearRuntime() noexcept;
};

} // namespace World::Sim
