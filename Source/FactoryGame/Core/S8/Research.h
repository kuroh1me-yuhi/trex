// world - S8 研究流程（把 S3 的 TechState + 研究所接成 P1 可玩循环，引擎无关）。
//
// 数据流：
//   1) 研究所（Lab）每个周期消耗 1 个 research_pack，产 10 点研究点（S3 已有）；
//   2) 玩家/命令用 StartResearch 选一个科技节点；S3 在 tick 末尾把研究点入账并完成节点；
//   3) 本类只做「选节点 / 读进度 / 检测新完成 / 格式化」，不复制一份科技状态。
//
// P1 的 10 个节点与 3 个起始知识见 TechSlice.h；研究点不够时研究所继续跑，
// 点数会累积到 TechState.Points（S3 的语义）。
// S11 起科技表全量开放：StartTech 可以研究任意节点，StartNext 在 P1 切片研究完后
// 继续按科技表顺序找下一个可研究节点。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactoryGame/Core/S8/TechSlice.h"
#include "FactorySim/Core/Sim/SimWorld.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace World::Game
{

class FResearchModel
{
public:
    /// 清空「最近完成」缓存（世界重建/读档时调用；不碰 SimWorld 的科技状态）。
    void Reset();

    /// P1 开局：标记 3 个起始知识（已研究过的节点不会重复写）。
    void InitializeP1(Sim::SimWorld& World);

    /**
     * 入队一条 S3 StartResearch 命令（不推进模拟，调用方决定何时 Step）。
     * 失败（未知 / 已研究 / 另一个节点进行中 / 前置未满足）时返回 false 并写 OutError。
     */
    bool StartTech(Sim::SimWorld& World, std::uint16_t TechId,
                   std::string* OutError = nullptr);
    /// 按 P1 顺序选下一个可开始节点；切片研究完后按科技表顺序继续。
    bool StartNext(Sim::SimWorld& World, std::string* OutError = nullptr);

    /// 每个固定步之后调用：检测新完成的节点，返回可读的解锁提示（只在下一次调用前有效）。
    /// 内部保留上一次的 Researched 快照；世界重建后调用 Reset()。
    const std::vector<std::string>& PollUnlocks(const Sim::SimWorld& World);

    bool IsResearching(const Sim::SimWorld& World) const noexcept
    {
        return World.GetTech().CurrentTech != Data::InvalidId;
    }
    std::uint16_t GetCurrentTech(const Sim::SimWorld& World) const noexcept
    {
        return World.GetTech().CurrentTech;
    }
    std::uint32_t GetPoints(const Sim::SimWorld& World) const noexcept
    {
        return World.GetTech().Points;
    }
    int32_t GetResearchedCount(const Sim::SimWorld& World) const noexcept
    {
        return CountResearchedP1Techs(World);
    }

    std::string FormatStatus(const Sim::SimWorld& World) const
    {
        return FormatTechStatus(World);
    }
    std::string FormatList(const Sim::SimWorld& World) const
    {
        return FormatTechList(World);
    }

    /// 最近一次 PollUnlocks 的文本（HUD 用）。
    const std::vector<std::string>& GetRecentUnlocks() const noexcept
    {
        return RecentUnlocks;
    }

private:
    std::array<bool, Data::Techs.size()> LastResearched{};
    bool bHasSnapshot = false;
    std::vector<std::string> RecentUnlocks;
};

} // namespace World::Game
