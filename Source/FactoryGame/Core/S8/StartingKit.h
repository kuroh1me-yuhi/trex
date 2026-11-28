// world - 开局起始物资（引擎无关）。
//
// S43 删除试玩场景后，原 P1 / S7 演示模块中的起始物资迁到这里：
//   - GiveP1StartingKit：Clean 新世界开局（种子世界 / world.newgame）使用；
//   - GiveS7StartingKit：S7 会话（StartS7Session，S14 验收基线）使用。
#pragma once

#include "FactoryGame/Core/S7/Inventory.h"

namespace World::Game
{

/// P1 起始物资：S7 全套 + 研究包 / 电路 / 钢板 / 石砖（够造研究所、炮塔、墙）。
void GiveP1StartingKit(FInventory& Inventory);

/// S7 起始物资：够建 2 条完整产线（含 200 煤给发电机）。
void GiveS7StartingKit(FInventory& Inventory);

} // namespace World::Game
