// world - S7 供电可视化模型实现（供电塔范围供电，无电线）。
#include "FactoryGame/Core/S7/PowerOverlayModel.h"

#include <algorithm>
#include <cstdio>

namespace World::Game
{

void FPowerOverlayModel::Rebuild(
    const Sim::SimWorld& World,
    const std::function<float(std::int32_t, std::int32_t)>& GroundHeightCm)
{
    (void)GroundHeightCm; // 不再画线，地面高度只给旧连线用。
    Data = FPowerOverlayData{};

    const Sim::SimStats& Summary = World.GetStats();
    Data.GenerationKw = Summary.PowerGenerationKw;
    Data.LoadKw = Summary.PowerLoadKw;
    Data.MinSupplyPercent = static_cast<std::int32_t>(Summary.PowerSupplyPercent);
    Data.ComponentCount = static_cast<std::int32_t>(Summary.PowerComponentCount);

    const Sim::PowerGrid& Grid = World.GetPowerGrid();

    for (const Sim::Machine& Machine : World.Machines())
    {
        if (!Machine.bAlive || !Machine.IsPowerNode())
        {
            continue;
        }

        FPowerPip Pip;
        Pip.X = Machine.X;
        Pip.Y = Machine.Y;
        Pip.Width = Machine.EffectiveWidth();
        Pip.Height = Machine.EffectiveHeight();
        Pip.Component = Grid.ComponentOfMachine(Machine.Id);
        Pip.SupplyPercent = static_cast<std::int32_t>(Machine.SupplyPercent);
        Pip.DefId = Machine.DefId;
        Pip.bPowered = Machine.SupplyPercent > 0;

        if (Machine.IsGenerator())
        {
            Pip.State = EPowerPipState::Generator;
            Pip.bPowered = Machine.bFuelActive || Machine.FuelTicks > 0;
            ++Data.Generators;
        }
        else if (Machine.IsPowerPole())
        {
            Pip.State = EPowerPipState::Pole;
            ++Data.Poles;
        }
        else if (Machine.ConsumeKw > 0)
        {
            if (Machine.SupplyPercent == 0)
            {
                Pip.State = EPowerPipState::Unpowered;
                ++Data.UnpoweredMachines;
            }
            else if (Machine.SupplyPercent < 100)
            {
                Pip.State = EPowerPipState::Partial;
                ++Data.PoweredMachines;
            }
            else
            {
                Pip.State = EPowerPipState::Connected;
                ++Data.PoweredMachines;
            }
        }
        else
        {
            Pip.State = EPowerPipState::Connected;
        }

        Data.Pips.push_back(Pip);
    }

    Data.NodeCount = static_cast<int32_t>(Data.Pips.size());
    Data.bAnyPower = Data.GenerationKw > 0;

    // 警告文本（ASCII）：HUD 顶部一行。
    if (Data.NodeCount == 0)
    {
        Data.Warning = "NO POWER GRID";
    }
    else if (Data.Poles == 0 && Data.LoadKw > 0)
    {
        Data.Warning = "NO SUPPLY TOWER: BUILD A POWER TOWER";
    }
    else if (!Data.bAnyPower && Data.LoadKw > 0)
    {
        Data.Warning = "NO GENERATION: FILL GENERATORS WITH FUEL";
    }
    else if (Data.UnpoweredMachines > 0)
    {
        char Buffer[128];
        std::snprintf(Buffer, sizeof(Buffer), "NO POWER: %d MACHINE(S) OUTSIDE TOWER RANGE",
                      Data.UnpoweredMachines);
        Data.Warning = Buffer;
    }
    else if (Data.MinSupplyPercent < 100)
    {
        char Buffer[128];
        std::snprintf(Buffer, sizeof(Buffer), "LOW POWER: SUPPLY %d%%", Data.MinSupplyPercent);
        Data.Warning = Buffer;
    }
}

const FPowerPip* FPowerOverlayModel::FindPipAt(std::int32_t X, std::int32_t Y) const
{
    for (const FPowerPip& Pip : Data.Pips)
    {
        if (X >= Pip.X && X < Pip.X + Pip.Width && Y >= Pip.Y && Y < Pip.Y + Pip.Height)
        {
            return &Pip;
        }
    }
    return nullptr;
}

std::string FPowerOverlayModel::FormatSummary() const
{
    char Buffer[512];
    std::snprintf(Buffer, sizeof(Buffer),
                  "power nodes=%d towers=%d gen=%dkW load=%dkW minSupply=%d%% "
                  "powered=%d unpowered=%d pips=%d wires=0 warning=\"%s\"",
                  Data.NodeCount, Data.ComponentCount, Data.GenerationKw, Data.LoadKw,
                  Data.MinSupplyPercent, Data.PoweredMachines, Data.UnpoweredMachines,
                  static_cast<int>(Data.Pips.size()), Data.Warning.c_str());
    return std::string(Buffer);
}

} // namespace World::Game
