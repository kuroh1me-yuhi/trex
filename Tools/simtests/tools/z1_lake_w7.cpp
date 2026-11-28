// world - W7 诊断工具：复算 FactoryWater::LakeLevelCmFor 的水位（只读，不进 ctest）。
//
// 与 Source/FactoryGame/Private/FactoryWater.cpp 里的 LakeLevelCmFor 逐行对应（1024 m 水位格、
// 33x33 / 32 m 采样、湖掩码 4 连通洪泛、盆底 + LakeDepthCm、溢流口夹住），用来在进引擎之前
// 就把「这条湖的水位 / 淹水面积 / 岸线长度」算出来，给湖泊验收机位和水位规则提供数字。
//
//   build/w7-simtools/z1_lake_w7 [--seed N] --tile X Y [--tile X Y ...]
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace
{

using World::WorldGen::Biome;
using World::WorldGen::BiomeIndex;
using World::WorldGen::BiomeWeights;
using World::WorldGen::TerrainGenerator;

constexpr double LevelCellCm = 102400.0;
constexpr int GridCells = 33;
constexpr double GridPitchCm = LevelCellCm / (GridCells - 1);
constexpr double LakeLiftCm = 8.0;         // FactoryWater.h 默认
constexpr double LakeShoreSubmergeCm = 10.0;

struct FBowl
{
    bool bFound = false;
    std::int32_t BasinMinCm = 0;
    std::int32_t RimCm = 0;
    std::int32_t FillCm = 0;
    std::int32_t LevelCm = 0;
    std::int64_t MaskCells = 0;
    std::int64_t WetCells = 0;
    std::int64_t ShoreCells = 0;
    std::int64_t MinDepthCm = 0;
    std::int64_t MaxDepthCm = 0;
    double WetAreaM2 = 0.0;
    double MaskAreaM2 = 0.0;
    std::int64_t CameraTileX = 0;
    std::int64_t CameraTileY = 0;
    double CameraYawDeg = 0.0;
};

FBowl Evaluate(TerrainGenerator& Terrain, std::int64_t TileX, std::int64_t TileY)
{
    FBowl Out;
    const double XCm = static_cast<double>(TileX) * 100.0;
    const double YCm = static_cast<double>(TileY) * 100.0;
    const int CellX = static_cast<int>(std::floor(XCm / LevelCellCm));
    const int CellY = static_cast<int>(std::floor(YCm / LevelCellCm));
    const double OriginX = CellX * LevelCellCm;
    const double OriginY = CellY * LevelCellCm;

    const int Count = GridCells * GridCells;
    std::vector<std::int32_t> Height(static_cast<std::size_t>(Count), 0);
    std::vector<std::uint8_t> Mask(static_cast<std::size_t>(Count), 0);
    // SampleHeightCm / SampleBiomeWeights 收的是**格索引**（tile），不是 cm：这里的网格步长
    // 32 m = 32 tile，水位格 1024 m = 1024 tile，与 FactoryWater.cpp 里的 TileOf() 一致。
    const std::int64_t OriginTileX = static_cast<std::int64_t>(CellX) * 1024;
    const std::int64_t OriginTileY = static_cast<std::int64_t>(CellY) * 1024;
    for (int J = 0; J < GridCells; ++J)
    {
        for (int I = 0; I < GridCells; ++I)
        {
            const std::int64_t X = OriginTileX + static_cast<std::int64_t>(I) * 32;
            const std::int64_t Y = OriginTileY + static_cast<std::int64_t>(J) * 32;
            const std::size_t Index = static_cast<std::size_t>(J) * GridCells + I;
            Height[Index] = Terrain.SampleHeightCm(X, Y);
            const BiomeWeights W = Terrain.SampleBiomeWeights(X, Y);
            Mask[Index] = W.Value[BiomeIndex(Biome::Lake)] >= 64 ? 1 : 0;
        }
    }

    const int QueryI = std::clamp(
        static_cast<int>(std::lround((TileX - OriginTileX) / 32.0)), 0, GridCells - 1);
    const int QueryJ = std::clamp(
        static_cast<int>(std::lround((TileY - OriginTileY) / 32.0)), 0, GridCells - 1);
    int SeedI = -1;
    int SeedJ = -1;
    int BestDist = 1 << 30;
    for (int J = 0; J < GridCells; ++J)
    {
        for (int I = 0; I < GridCells; ++I)
        {
            if (!Mask[static_cast<std::size_t>(J) * GridCells + I])
            {
                continue;
            }
            const int Dist = (I - QueryI) * (I - QueryI) + (J - QueryJ) * (J - QueryJ);
            if (Dist < BestDist)
            {
                BestDist = Dist;
                SeedI = I;
                SeedJ = J;
            }
        }
    }
    if (SeedI < 0)
    {
        return Out;
    }

    static const int Dx[4] = {1, -1, 0, 0};
    static const int Dy[4] = {0, 0, 1, -1};
    std::vector<std::uint8_t> Visited(static_cast<std::size_t>(Count), 0);
    std::vector<long> Stack{static_cast<long>(SeedJ) * GridCells + SeedI};
    Visited[static_cast<std::size_t>(Stack.back())] = 1;
    std::int32_t BasinMinCm = 1 << 30;
    std::int32_t RimCm = 1 << 30;
    while (!Stack.empty())
    {
        const long Index = Stack.back();
        Stack.pop_back();
        const int I = static_cast<int>(Index % GridCells);
        const int J = static_cast<int>(Index / GridCells);
        BasinMinCm = std::min(BasinMinCm, Height[static_cast<std::size_t>(Index)]);
        for (int Dir = 0; Dir < 4; ++Dir)
        {
            const int NI = I + Dx[Dir];
            const int NJ = J + Dy[Dir];
            if (NI < 0 || NJ < 0 || NI >= GridCells || NJ >= GridCells)
            {
                RimCm = std::min(RimCm, Height[static_cast<std::size_t>(Index)]);
                continue;
            }
            const std::size_t NIndex = static_cast<std::size_t>(NJ) * GridCells + NI;
            if (!Mask[NIndex])
            {
                RimCm = std::min(RimCm, Height[static_cast<std::size_t>(Index)]);
                continue;
            }
            if (Visited[NIndex])
            {
                continue;
            }
            Visited[NIndex] = 1;
            Stack.push_back(static_cast<long>(NJ) * GridCells + NI);
        }
    }
    if (BasinMinCm == (1 << 30))
    {
        return Out;
    }

    const std::int32_t DepthCm = static_cast<std::int32_t>(Terrain.GetSettings().LakeDepthCm);
    const std::int32_t FillCm = BasinMinCm + DepthCm;
    const std::int32_t BrimCm = RimCm == (1 << 30) ? FillCm : std::min(FillCm, RimCm);
    const std::int32_t LevelCm =
        BrimCm + static_cast<std::int32_t>(LakeLiftCm + LakeShoreSubmergeCm);
    const double CellM2 = (GridPitchCm / 100.0) * (GridPitchCm / 100.0);

    Out.bFound = true;
    Out.BasinMinCm = BasinMinCm;
    Out.RimCm = RimCm;
    Out.FillCm = FillCm;
    Out.LevelCm = LevelCm;
    Out.MinDepthCm = 1 << 30;
    std::vector<std::uint8_t> Wet(static_cast<std::size_t>(Count), 0);
    for (int J = 0; J < GridCells; ++J)
    {
        for (int I = 0; I < GridCells; ++I)
        {
            const std::size_t Index = static_cast<std::size_t>(J) * GridCells + I;
            if (!Visited[Index])
            {
                continue;  // 只算本条湖盆
            }
            Out.MaskCells++;
            Out.MaskAreaM2 += CellM2;
            if (Height[Index] <= LevelCm)
            {
                Wet[Index] = 1;
                Out.WetCells++;
                Out.WetAreaM2 += CellM2;
                const std::int64_t Depth = static_cast<std::int64_t>(LevelCm) - Height[Index];
                Out.MinDepthCm = std::min<std::int64_t>(Out.MinDepthCm, Depth);
                Out.MaxDepthCm = std::max<std::int64_t>(Out.MaxDepthCm, Depth);
            }
        }
    }
    if (Out.WetCells > 0)
    {
        double SumX = 0.0;
        double SumY = 0.0;
        for (int J = 0; J < GridCells; ++J)
        {
            for (int I = 0; I < GridCells; ++I)
            {
                const std::size_t Index = static_cast<std::size_t>(J) * GridCells + I;
                if (!Wet[Index])
                {
                    continue;
                }
                SumX += static_cast<double>(OriginTileX + static_cast<std::int64_t>(I) * 32);
                SumY += static_cast<double>(OriginTileY + static_cast<std::int64_t>(J) * 32);
            }
        }
        const double CenterX = SumX / static_cast<double>(Out.WetCells);
        const double CenterY = SumY / static_cast<double>(Out.WetCells);
        // 岸上机位：离水面重心最近的那块「水格」，往背离重心方向退 10 m，朝重心看
        double BestDist = 1.0e30;
        double ShoreX = 0.0;
        double ShoreY = 0.0;
        for (int J = 0; J < GridCells; ++J)
        {
            for (int I = 0; I < GridCells; ++I)
            {
                const std::size_t Index = static_cast<std::size_t>(J) * GridCells + I;
                if (!Wet[Index])
                {
                    continue;
                }
                const double X = static_cast<double>(OriginTileX + static_cast<std::int64_t>(I) * 32);
                const double Y = static_cast<double>(OriginTileY + static_cast<std::int64_t>(J) * 32);
                const double Dist = (X - CenterX) * (X - CenterX) + (Y - CenterY) * (Y - CenterY);
                if (Dist < BestDist)
                {
                    BestDist = Dist;
                    ShoreX = X;
                    ShoreY = Y;
                }
            }
        }
        double DirX = CenterX - ShoreX;
        double DirY = CenterY - ShoreY;
        const double Len = std::sqrt(DirX * DirX + DirY * DirY);
        if (Len < 1.0)
        {
            DirX = 1.0;
            DirY = 0.0;
        }
        else
        {
            DirX /= Len;
            DirY /= Len;
        }
        const double CamX = ShoreX - DirX * 10.0;  // 退到岸上 10 m（tile = 1 m）
        const double CamY = ShoreY - DirY * 10.0;
        Out.CameraYawDeg = std::atan2(DirY, DirX) * 180.0 / 3.14159265358979;
        Out.CameraTileX = static_cast<std::int64_t>(std::lround(CamX));
        Out.CameraTileY = static_cast<std::int64_t>(std::lround(CamY));
        for (int J = 0; J < GridCells; ++J)
        {
            for (int I = 0; I < GridCells; ++I)
            {
                const std::size_t Index = static_cast<std::size_t>(J) * GridCells + I;
                if (!Wet[Index])
                {
                    continue;
                }
                bool bShore = false;
                for (int Dir = 0; Dir < 4 && !bShore; ++Dir)
                {
                    const int NI = I + Dx[Dir];
                    const int NJ = J + Dy[Dir];
                    if (NI < 0 || NJ < 0 || NI >= GridCells || NJ >= GridCells)
                    {
                        continue;
                    }
                    bShore = Wet[static_cast<std::size_t>(NJ) * GridCells + NI] == 0;
                }
                Out.ShoreCells += bShore ? 1 : 0;
            }
        }
    }
    else
    {
        Out.MinDepthCm = 0;
    }
    return Out;
}

} // namespace

int main(int ArgC, char** ArgV)
{
    std::uint32_t Seed = 20261122;
    std::vector<std::pair<std::int64_t, std::int64_t>> Tiles;
    for (int I = 1; I < ArgC; ++I)
    {
        const char* A = ArgV[I];
        if (std::strcmp(A, "--seed") == 0 && I + 1 < ArgC)
        {
            Seed = static_cast<std::uint32_t>(std::strtoul(ArgV[++I], nullptr, 10));
        }
        else if (std::strcmp(A, "--tile") == 0 && I + 2 < ArgC)
        {
            const std::int64_t X = std::strtoll(ArgV[++I], nullptr, 10);
            const std::int64_t Y = std::strtoll(ArgV[++I], nullptr, 10);
            Tiles.emplace_back(X, Y);
        }
    }
    if (Tiles.empty())
    {
        std::fprintf(stderr, "usage: z1_lake_w7 [--seed N] --tile X Y [--tile X Y ...]\n");
        return 2;
    }

    TerrainGenerator Terrain(Seed);
    std::printf("W7 湖面水位（LakeLevelCmFor 复算）seed=%u depthCm=%d lift=%.0f submerge=%.0f\n",
                Seed, static_cast<int>(Terrain.GetSettings().LakeDepthCm), LakeLiftCm,
                LakeShoreSubmergeCm);
    for (const auto& Tile : Tiles)
    {
        const FBowl Bow = Evaluate(Terrain, Tile.first, Tile.second);
        if (!Bow.bFound)
        {
            std::printf("tile=(%lld,%lld) 无湖掩码\n", static_cast<long long>(Tile.first),
                        static_cast<long long>(Tile.second));
            continue;
        }
        std::printf(
            "tile=(%lld,%lld) level=%dcm basinMin=%d rim=%d fill=%d | wet=%.0fm2 (%.1f%% of mask "
            "%.0fm2) shore=%.0fm depth=[%lld..%lld]cm maskCells=%lld | cam tile=(%lld,%lld) "
            "yaw=%.0f\n",
            static_cast<long long>(Tile.first), static_cast<long long>(Tile.second), Bow.LevelCm,
            Bow.BasinMinCm, Bow.RimCm == (1 << 30) ? -1 : Bow.RimCm, Bow.FillCm, Bow.WetAreaM2,
            Bow.MaskAreaM2 > 0.0 ? 100.0 * Bow.WetAreaM2 / Bow.MaskAreaM2 : 0.0,
            Bow.MaskAreaM2, static_cast<double>(Bow.ShoreCells) * GridPitchCm / 100.0,
            static_cast<long long>(Bow.MinDepthCm), static_cast<long long>(Bow.MaxDepthCm),
            static_cast<long long>(Bow.MaskCells), static_cast<long long>(Bow.CameraTileX),
            static_cast<long long>(Bow.CameraTileY), Bow.CameraYawDeg);
    }
    return 0;
}
