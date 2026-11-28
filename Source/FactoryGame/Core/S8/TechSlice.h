// world - S8 P1 科技切片（引擎无关）。
//
// S1 的 tech.json 有三条路线。S8 的 P1 切片只开放其中 10 个节点，另外 3 个
// （电力基础 / 物流基础 / 仓储基础）作为「P1 起始知识」直接标记已研究，
// 保证玩家开局就能造采矿机 / 熔炉 / 组装机 / 传送带 / 箱子 / 发电机 / 电线杆 / 研究所。
//
// S11 起：**科技表全量开放研究**（tech.json 的 50 个节点都能在科技树里点、都能研究），
// P1 切片保留为「推荐研究顺序 / HUD 的 NEXT / T 键的默认目标」：
//   - IsP1Tech / GetP1Techs / NextAvailableP1Tech 仍然只描述这 10 个节点；
//   - 解锁查询（IsRecipeUnlocked / IsBuildItemUnlocked）本来就遍历全表，语义不变；
//   - 新增 CountResearchedTechs / NextAvailableTech 给全表口径的 UI 用。
//
// 解锁语义直接来自 S1 的 TechDef::Unlocks（配方 Id 列表）：
//   - 建造物是否可造 = 「产出该建筑物品的建造配方」是否已解锁；
//   - 配方是否可设 = 配方 Id 是否在起始解锁或已研究节点的解锁列表里。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/SimWorld.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace World::Game
{

inline constexpr int32_t P1TechCount = 10;
inline constexpr int32_t P1StarterTechCount = 3;

struct FP1TechInfo
{
    std::uint16_t TechId = Data::InvalidId;
    const char* Key = "";
    const char* Label = "";
    const char* Route = "";
    std::uint16_t Cost = 0;
};

/// 固定顺序 = HUD/控制台的展示顺序，也是 `world.research next` 的优先级。
/// 顺序保证前置节点排在依赖它的节点之前（C++ 侧自检见 s8_test）。
const std::array<FP1TechInfo, P1TechCount>& GetP1Techs();

/// 3 个 P1 起始知识（不消耗研究点）。
const std::array<const char*, P1StarterTechCount>& GetP1StarterTechKeys();

std::uint16_t FindTechIdByKey(std::string_view Key) noexcept;
bool IsP1Tech(std::uint16_t TechId) noexcept;
bool IsP1StarterTech(std::uint16_t TechId) noexcept;

/// 把 3 个起始知识直接标记为已研究（P1 开局；读档时不调用，存档里已有）。
/// 这是 S8 对 S3 的唯一写操作：只写 TechState.Researched，不改变 tick 算法。
void ApplyP1StarterTechs(Sim::SimWorld& World);

/// S1 tech.json 的 startingUnlocks.recipes（含 S8 新增的 lab_p1 / research_pack_hand）。
bool IsStartingRecipe(std::uint16_t RecipeId) noexcept;

/// 配方是否已解锁：起始解锁 ∪ 任一已研究节点的 Unlocks。
bool IsRecipeUnlocked(const Sim::SimWorld& World, std::uint16_t RecipeId) noexcept;

/// 建造物是否已解锁；未解锁时 OutBlockingTech 返回「研究它就能解锁」的节点。
bool IsBuildItemUnlocked(const Sim::SimWorld& World, std::uint16_t BuildingItemId,
                         std::uint16_t* OutBlockingTech = nullptr) noexcept;

/// 未解锁建造物的 HUD 原因（英文 ASCII）："LOCKED: RESEARCH turret_automation"。
std::string BuildLockReason(const Sim::SimWorld& World, std::uint16_t BuildingItemId);

/// "TECH 3/50  RESEARCH defense_basics 0/25  POINTS 0" / "TECH 3/50  IDLE  NEXT belt_2"。
/// S11 起分母是**全表科技数**（科技树展示全部节点）；NEXT 仍优先 P1 切片顺序。
std::string FormatTechStatus(const Sim::SimWorld& World);

/// 全部科技清单（world.tech 用；一行一个节点，含路线/状态/解锁）。
std::string FormatTechList(const Sim::SimWorld& World);

/// 下一个可开始的 P1 节点（按切片顺序；没有返回 InvalidId）。
std::uint16_t NextAvailableP1Tech(const Sim::SimWorld& World) noexcept;

/// 全表下一个可研究节点（P1 切片优先，其次按科技表顺序；没有返回 InvalidId）。
std::uint16_t NextAvailableTech(const Sim::SimWorld& World) noexcept;

int32_t CountResearchedP1Techs(const Sim::SimWorld& World) noexcept;

/// S11：全表已研究科技数（HUD/科技树分母）。
int32_t CountResearchedTechs(const Sim::SimWorld& World) noexcept;

} // namespace World::Game
