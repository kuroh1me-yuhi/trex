// world - 地表重建迁移（v2/v3/v4 世界数据 → v5 世界数据；引擎无关）。
//
// 背景：S24/S24.1/S24.2 只改了网格表现，世界数据还是 v2；S26 把 TerrainGenerator 的
// **生成数据**换成 v3（域扭曲 + ridged multifractal + 侵蚀 + 河谷/海岸/悬崖 + 气候带）；
// S49 又把低地基面换成 v5（台地化低地 / 去波浪化，见 TerrainGenerator.h 文件头）。
// 旧存档里的区块差分是「相对旧高度图」的地块改动，与当前地表对不上，继续叠加会得到
// 悬空/埋地的地表，所以读档时按下面的策略处理（不做静默叠加）。
//
// 本实现与版本号**解耦**：Parameters 只收 From/To 两个版本号，任何「旧档 → 当前档」
// 都走同一条路径（SaveFormat::NeedsTerrainRebuild 判定），S49 的 v4 → v5 不需要新代码。
//
//   1. 丢弃全部区块差分（ChunkSave::Terrain.Clear()）：地表用同一 Seed 按 v3 重新生成；
//   2. 机器/管道/遗留传送带**保留在原坐标**（重投影：X/Y 不变，落地高度由新地表决定）；
//   3. 「越界」的条目丢弃并计数：
//        - 坐标超出 Sim::MaxWorldTile；
//        - 新地表在 1×1/脚点中心为海洋（海洋权重占优）或低于海平面（水下）。
//      这里的「越界」指「越出新地表的可建造范围」，与坐标越界合并统计；
//   4. 丢弃的实体只置 bAlive=false（快照下标 = EntityId，不能删除数组元素），
//      指向被丢弃管道的 PipeEdge 一并过滤；
//   5. 返回的报告里有面向玩家的中文提示（含保留/丢弃数量），读档器写进
//      SaveFileInfo / SaveLoadReport，游戏层负责显示。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySave/Core/SaveFormat.h"

#include <cstdint>
#include <string>

namespace World::Save::Migration
{

struct TerrainRebuildReport
{
    bool bRebuilt = false;
    std::uint32_t FromWorldGenVersion = 0;
    std::uint32_t ToWorldGenVersion = 0;
    std::uint32_t ClearedChunks = 0;   // 清掉差分（含空差分）的区块记录数
    std::uint32_t ClearedEdits = 0;    // 清掉的地块改动条数
    std::uint32_t ClearedTerrainEdits = 0; // C1：清掉的地形高度编辑格数
    std::uint32_t KeptMachines = 0;
    std::uint32_t DroppedMachines = 0;
    std::uint32_t KeptPipes = 0;
    std::uint32_t DroppedPipes = 0;
    std::uint32_t KeptBelts = 0;
    std::uint32_t DroppedBelts = 0;
    std::uint32_t DroppedPipeEdges = 0;
    /// 面向玩家的提示（中文，单行）。
    std::string Message;
};

/// 把 Game 的地表重建到 ToWorldGenVersion（From >= To 时什么都不做，bRebuilt=false）。
/// 需要 Game.World.Seed 已经就绪（读档器在解析完 World 块之后调用）。
TerrainRebuildReport RebuildTerrainForWorldGen(SaveGame& Game, std::uint32_t FromWorldGenVersion,
                                               std::uint32_t ToWorldGenVersion);

} // namespace World::Save::Migration
