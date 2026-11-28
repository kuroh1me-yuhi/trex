// world - S7 建造系统（网格吸附 / 幽灵校验 / 拆除，引擎无关）。
//
// 玩家在俯视建造相机里对着 1×1 m 的地块网格放置机器：
//   - 建造前先算「幽灵状态」：能否放、为什么不能（占位/资源/矿脉/海洋）、缺什么材料；
//   - 放置 = 扣背包材料 → 入队 S3 命令（BuildMachine / BuildBelt）→ 立刻跑一步 → 看结果，
//     失败则原样退还材料（S3 只认命令，S7 负责材料这一层）；
//   - 拆除 = 入队 RemoveTile（一台机器占多格，点任一格都删整台），框选批量拆除去重；
//   - 采矿机放下后自动把产物设成脚点下最多的矿种（S2 矿脉 → S3 SetMinerOutput）。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace World::Game
{

/// 幽灵/建造的失败原因。HUD 只显示 ASCII 文本（引擎默认字体没有中文字形）。
enum class EBuildIssue : std::uint8_t
{
    Ok = 0,
    NoSelection = 1,
    OutOfBounds = 2,
    Occupied = 3,
    Ocean = 4,
    NoOre = 5,
    NotEnoughResources = 6,
    InvalidDef = 7,
    NothingHere = 8,
    Locked = 9, // S8：科技未解锁
};

const char* BuildIssueKey(EBuildIssue Issue) noexcept;
const char* BuildIssueText(EBuildIssue Issue) noexcept;

/// 一种可建造物。ItemId 是背包里消耗的建筑物品（S1 Items），DefId 是 S3 的 MachineDef。
struct FBuildDef
{
    std::uint16_t DefId = Data::InvalidId;
    std::uint16_t ItemId = Data::InvalidId;
    const char* Key = "";
    const char* Label = "";
    bool bBelt = false; // 遗留传送带（S13.3 起不在建造栏）
    bool bPipe = false; // S13.3 管道（BuildPipe 命令）
    std::uint8_t Tier = 1;
};

inline constexpr int32_t BuildDefCount = 23;

// ---- 清单 8/9/10：建造栏分类 / 机械子类 / 尺寸筛选 ----
// 三个维度与 MachineDef 的 Category / Group / Size 一一对应；枚举顺序就是滚轮的循环顺序。
// "标签先于数据存在"：装饰/载具、巨构/天体机械当前建造栏没有条目，筛选结果为空是允许的。
enum class EBuildFilter : std::uint8_t
{
    All = 0,
    // 清单 8：大分类
    CategoryBuilding,
    CategoryMachine,
    CategoryDecoration,
    CategoryVehicle,
    // 清单 9：机械子类
    GroupShaping,
    GroupReaction,
    GroupSynthesis,
    GroupStorage,
    GroupPower,
    GroupOther,
    // 清单 10：尺寸
    SizeSmall,
    SizeLarge,
    SizeMega,
    SizeOrbital,
    Count,
};

/// 筛选名（HUD 标题用）。All 返回 "全部"。
const char* BuildFilterName(EBuildFilter Filter) noexcept;

/// 某建造项是否匹配筛选。分类按 MachineDef::Category，机械子类按 Group，尺寸按 Size；
/// All 恒匹配；无法归类（DefId 无效）的条目在任何具体筛选下都隐藏。
bool BuildDefMatchesFilter(const FBuildDef& Def, EBuildFilter Filter) noexcept;

/// 固定顺序 = 建造栏 1..23（前 5 个是任务要求的 5 台机器；9/0 键选研究所/机枪塔；
/// S11 追加 8 台工厂变体，15..20 是 T2 机器；S12 起 21/22 是分流器/合流器机器；
/// S13.3 起 4 / 12 / 13 换成管道 I/II/III，23 是管道泵；旧传送带数据保留但不再进建造栏）。
const std::array<FBuildDef, BuildDefCount>& GetBuildDefs();

/// 建造材料：直接取 S1 配方的输入（优先「手搓」配方），不另写一份数值表。
struct FBuildCost
{
    std::array<Sim::ItemStack, Data::MaxRecipeInputs> Parts{};
    int32_t Count = 0;
    bool bHandRecipe = false;
    std::uint16_t RecipeId = Data::InvalidId;
};

const FBuildCost& GetBuildCost(std::uint16_t BuildingItemId);

/// 幽灵预览的完整状态（表现层只读这个结构）。
struct FGhostState
{
    bool bVisible = false;
    bool bValid = false;
    const FBuildDef* Def = nullptr;
    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::uint8_t Rotation = 0;
    std::int32_t Width = 1;
    std::int32_t Height = 1;
    EBuildIssue Issue = EBuildIssue::NoSelection;
    std::string Reason;
    FBuildCost Cost;
    std::array<Sim::ItemStack, Data::MaxRecipeInputs> Missing{};
    int32_t MissingCount = 0;
    std::string MissingText;
};

struct FBuildOutcome
{
    bool bOk = false;
    EBuildIssue Issue = EBuildIssue::Ok;
    std::string Error;
    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::uint16_t DefId = Data::InvalidId;
    std::int32_t EntityId = -1;
    std::int32_t CostConsumed = 0;
    /// C2：落成后的足迹（含旋转；传送带/管道 = 1×1）。放置压平与植被摧毁用它算矩形。
    std::int32_t Width = 1;
    std::int32_t Height = 1;
};

struct FDemolishReport
{
    bool bOk = false;
    int32_t Machines = 0;
    int32_t Belts = 0;
    int32_t Pipes = 0; // S13.3
    int32_t Commands = 0;
    int32_t Rejected = 0;
    std::int32_t CostRefunded = 0;
};

class FBuildSystem
{
public:
    FBuildSystem(Sim::SimWorld& InWorld, const WorldGen::TerrainGenerator& InTerrain,
                 FInventory& InInventory, FOreField& InOre);

    FBuildSystem(const FBuildSystem&) = delete;
    FBuildSystem& operator=(const FBuildSystem&) = delete;
    FBuildSystem(FBuildSystem&&) = default;
    FBuildSystem& operator=(FBuildSystem&&) = delete;

    /// 入队一条命令后如何推进模拟。UE 侧设为 FSimRuntime::StepFixed(1)（带指标统计），
    /// 纯 C++ 测试用默认的 World.Step()。
    void SetStepHook(std::function<int()> InHook);
    int StepOnce();

    /// S8：科技门。返回 false 时幽灵/建造给出 Locked + 原因；默认空 = 不限制（S7 行为）。
    /// 参数：建造配方 Id（GetBuildCost().RecipeId）与建筑物品 Id。
    using FBuildGate = std::function<bool(std::uint16_t RecipeId, std::uint16_t ItemId,
                                          std::string* OutReason)>;
    void SetBuildGate(FBuildGate Gate);

    // ---- 选择与旋转 ----

    int32_t GetSelectedIndex() const noexcept
    {
        return SelectedIndex;
    }
    const FBuildDef* GetSelectedDef() const;
    void SelectIndex(int32_t Index);
    /// 按建筑物品选中；背包里没有该物品也允许选（幽灵会提示资源不足）。
    bool SelectBuildingItem(std::uint16_t ItemId);
    void CycleSelection(int32_t Delta = 1);

    // ---- 清单 8/9/10：建造栏筛选 ----
    /// 当前筛选（默认 All=不过滤）。切换只影响显示与 [ ] 循环范围，数字键 1..0 仍按绝对下标选择。
    EBuildFilter GetBuildFilter() const noexcept { return BuildFilter; }
    void SetBuildFilter(EBuildFilter Filter);
    /// 按滚轮上/下的循环顺序切到下一个/上一个筛选并回传新值。
    EBuildFilter CycleBuildFilter(int32_t Delta);
    /// 当前筛选下可见的建造项绝对下标（保持建造栏顺序）。
    std::vector<int32_t> VisibleBuildIndices() const;
    /// 在当前筛选可见项里循环选中（供 [ ] 在筛选态下使用）；无可见项时不改变选择。
    void CycleSelectionInFilter(int32_t Delta);

    void Rotate();
    std::uint8_t GetRotation() const noexcept
    {
        return Rotation;
    }
    void SetRotation(std::uint8_t InRotation) noexcept
    {
        Rotation = static_cast<std::uint8_t>(InRotation & 3u);
    }
    /// 背包物品是否是可建造物；可选返回对应的 DefId。
    static bool IsBuildableItem(std::uint16_t ItemId, std::uint16_t* OutDefId = nullptr);

    // ---- 幽灵 ----

    /// 用当前选择/旋转校验 (X,Y)，结果缓存在 GetGhost()。
    FGhostState UpdateGhost(std::int32_t X, std::int32_t Y);
    const FGhostState& GetGhost() const noexcept
    {
        return Ghost;
    }
    /// 纯函数版本（不改缓存），测试用。
    FGhostState ValidateAt(std::int32_t X, std::int32_t Y) const;
    FGhostState ValidateWith(std::int32_t X, std::int32_t Y, std::uint8_t InRotation,
                             const FBuildDef* Def) const;
    void SetGhostVisible(bool bVisible) noexcept
    {
        Ghost.bVisible = bVisible;
    }

    // ---- 建造 / 拆除 ----

    FBuildOutcome BuildAt(std::int32_t X, std::int32_t Y);
    FBuildOutcome BuildWith(std::int32_t X, std::int32_t Y, std::uint8_t InRotation,
                            const FBuildDef* Def, bool bConsumeCosts);
    FBuildOutcome DemolishAt(std::int32_t X, std::int32_t Y);
    /// 归一化矩形后批量拆除；一台机器只发一条命令（点它任一格都删整台）。
    FDemolishReport DemolishRect(std::int32_t X0, std::int32_t Y0, std::int32_t X1, std::int32_t Y1);

    // ---- 机器配置（demo 与玩家面板共用） ----

    bool SetRecipeAt(std::int32_t X, std::int32_t Y, std::uint16_t RecipeId,
                     std::string* OutError = nullptr);
    bool InsertAt(std::int32_t X, std::int32_t Y, std::uint16_t ItemId, int32_t Count,
                  std::string* OutError = nullptr);

    /**
     * E 交互 / world.feed：从背包往目标机器放物品（发电机燃料、熔炉原料、箱子存货）。
     * 先从背包扣，再走 S3 的 InsertItems；实际放入少于扣掉的部分会退回背包。
     * 返回实际放入件数（背包不够或目标不收则为 0）。
     */
    int32_t FeedFromInventory(std::int32_t X, std::int32_t Y, std::uint16_t ItemId, int32_t Count,
                              std::string* OutError = nullptr);

    // ---- 统计 ----

    int32_t GetBuiltMachines() const noexcept
    {
        return BuiltMachines;
    }
    int32_t GetBuiltBelts() const noexcept
    {
        return BuiltBelts;
    }
    /// S13.3：已放置的管道根数。
    int32_t GetBuiltPipes() const noexcept
    {
        return BuiltPipes;
    }
    int32_t GetDemolishedCount() const noexcept
    {
        return DemolishedCount;
    }
    int32_t GetRejectedCount() const noexcept
    {
        return RejectedCount;
    }
    /// 最近一次建造/拆除的可读摘要（控制台命令与报告用）。
    const std::string& GetLastActionText() const noexcept
    {
        return LastActionText;
    }

    /// 当前可建造物的材料是否够（HUD 快捷栏置灰用）。
    bool CanAfford(const FBuildDef& Def) const;

private:
    FBuildOutcome Reject(EBuildIssue Issue, std::int32_t X, std::int32_t Y, const FBuildDef* Def,
                         const char* Detail);
    void RefundCost(const FBuildCost& Cost, int32_t* OutRefunded);

    Sim::SimWorld& World;
    const WorldGen::TerrainGenerator& Terrain;
    FInventory& Inventory;
    FOreField& Ore;

    std::function<int()> StepHook;
    FBuildGate BuildGate;
    const FBuildDef* Selected = nullptr;
    int32_t SelectedIndex = 0;
    EBuildFilter BuildFilter = EBuildFilter::All;
    std::uint8_t Rotation = 0;
    FGhostState Ghost;

    int32_t BuiltMachines = 0;
    int32_t BuiltBelts = 0;
    int32_t BuiltPipes = 0; // S13.3
    int32_t DemolishedCount = 0;
    int32_t RejectedCount = 0;
    std::string LastActionText;
};

} // namespace World::Game
