// world - 开局起始物资实现（引擎无关）。
#include "FactoryGame/Core/S8/StartingKit.h"

#include "FactorySim/Core/Generated/DataTables.h"

namespace World::Game
{

void GiveP1StartingKit(FInventory& Inventory)
{
    Inventory.Clear();
    // 先放研究包：18 格背包刚好装下整套 P1 物资，顺序保证研究包不会被挤出。
    Inventory.AddItem(Data::FindItemId("research_pack"), 40);
    Inventory.AddItem(Data::FindItemId("circuit_board"), 20);
    Inventory.AddItem(Data::FindItemId("steel_plate"), 10);
    Inventory.AddItem(Data::FindItemId("electric_motor"), 6);
    Inventory.AddItem(Data::FindItemId("stone_brick"), 20);
    Inventory.AddItem(Data::FindItemId("copper_plate"), 20);
    // S7 产线材料（比 S7 起始包多留余量给研究所/炮塔/墙）。
    Inventory.AddItem(Data::FindItemId("iron_plate"), 80);
    Inventory.AddItem(Data::FindItemId("iron_gear"), 60);
    Inventory.AddItem(Data::FindItemId("copper_cable"), 50);
    Inventory.AddItem(Data::FindItemId("stone"), 60);
    Inventory.AddItem(Data::FindItemId("coal"), 300);
    Inventory.AddItem(Data::FindItemId("magnetite_ore"), 50);
}

void GiveS7StartingKit(FInventory& Inventory)
{
    Inventory.Clear();
    Inventory.AddItem(Data::FindItemId("iron_plate"), 60);
    Inventory.AddItem(Data::FindItemId("iron_gear"), 40);
    Inventory.AddItem(Data::FindItemId("copper_cable"), 30);
    Inventory.AddItem(Data::FindItemId("stone"), 20);
    Inventory.AddItem(Data::FindItemId("coal"), 200);
    Inventory.AddItem(Data::FindItemId("magnetite_ore"), 50); // 可先手喂熔炉
}

} // namespace World::Game
