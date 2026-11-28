// world - S7 供电可视化模型（引擎无关）。
//
// 2026-11-22 起电网改为「供电塔范围供电」，不再画任何电线：
//   - 每个电力节点（发电机/供电塔/耗电机器）一个状态点：有电/断电/部分供电；
//   - 不再生成连线（Wires 恒为空，仅供旧接口/报告兼容）；
//   - 断电机器数量与警告文本（HUD 顶部提示）。
// 覆盖与供电判定以 S3 `PowerGrid::Compute` 写回的 SupplyPercent 为准。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/SimWorld.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace World::Game
{

enum class EPowerPipState : std::uint8_t
{
    Connected = 0,  // 机器：有电（SupplyPercent > 0）
    Partial = 1,    // 机器：供电不足（0 < SupplyPercent < 100）
    Unpowered = 2,  // 机器：断电（未被供电塔覆盖 / 发电不足）
    Generator = 3,  // 发电机（有燃料 = 绿，没燃料 = 红）
    Pole = 4,       // 供电塔
};

struct FPowerPip
{
    std::int32_t X = 0; // 脚点地块
    std::int32_t Y = 0;
    std::int32_t Width = 1;
    std::int32_t Height = 1;
    EPowerPipState State = EPowerPipState::Unpowered;
    std::uint32_t Component = 0; // 覆盖它的供电塔下标；未覆盖为 InvalidEntityId
    std::int32_t SupplyPercent = 100;
    std::uint16_t DefId = Data::InvalidId;
    bool bPowered = false;
};

/// 历史连线数据；供电塔范围供电后不再生成。
struct FPowerWire
{
    float X0 = 0.0f;
    float Y0 = 0.0f;
    float Z0 = 0.0f;
    float X1 = 0.0f;
    float Y1 = 0.0f;
    float Z1 = 0.0f;
    std::uint32_t Component = 0;
};

struct FPowerOverlayData
{
    std::vector<FPowerPip> Pips;
    std::vector<FPowerWire> Wires; // 恒为空
    std::int32_t NodeCount = 0;
    std::int32_t ComponentCount = 0; // 供电塔数量（旧命名）
    std::int32_t PoweredMachines = 0;
    std::int32_t UnpoweredMachines = 0;
    std::int32_t Generators = 0;
    std::int32_t Poles = 0;
    std::int32_t GenerationKw = 0;
    std::int32_t LoadKw = 0;
    std::int32_t MinSupplyPercent = 100;
    bool bAnyPower = false;
    std::string Warning; // 空 = 没有警告（ASCII）
};

class FPowerOverlayModel
{
public:
    static constexpr int32_t MaxWireNodes = 256;
    static constexpr int32_t MaxWires = 2048;
    /// 历史常量：电线高度；不再使用。
    static constexpr float WireHeightCm = 200.0f;

    /// 重建可视化数据。GroundHeightCm 用于把地块坐标换算成世界 Z（可为空）。
    void Rebuild(const Sim::SimWorld& World,
                 const std::function<float(std::int32_t, std::int32_t)>& GroundHeightCm);

    const FPowerOverlayData& GetData() const noexcept
    {
        return Data;
    }

    /// 某个地块上的电力状态（HUD 悬停/选中机器时用）；没有电力节点返回 nullptr。
    const FPowerPip* FindPipAt(std::int32_t X, std::int32_t Y) const;
    std::string FormatSummary() const;

private:
    FPowerOverlayData Data;
};

} // namespace World::Game
