// world - S25 物品栏核心单元测试（10 快捷栏 + 40 背包 / 排序 / 分类 / 拆半 / 存档上限）。
//
// 这些测试跑在 CTest 下（Tools/simtests），只依赖引擎无关的 FInventory；
// UE 侧 world.s25test 再用真实 widget 入口跑一遍交互链路。
#include "TestMain.h"

#include "FactoryGame/Core/S7/Inventory.h"

#include <array>
#include <cstdint>

using World::Game::FInvFilter;
using World::Game::FInventory;
using World::Game::FInvResult;
using World::Game::InventoryBackpackSlots;
using World::Game::InventoryHotbarSlots;
using World::Game::InventorySaveSlots;
using World::Game::InventoryTotalSlots;

namespace
{
std::uint16_t Id(const char* Key)
{
    return World::Data::FindItemId(std::string(Key));
}
} // namespace

TEST("s25.capacity_layout")
{
    CHECK_EQ(InventoryHotbarSlots, 10);
    CHECK_EQ(InventoryBackpackSlots, 40);
    CHECK_EQ(InventoryTotalSlots, 50);
    // AUR1 存档格式固定 18 格；S25 扩容不改存档格式。
    CHECK_EQ(InventorySaveSlots, 18);

    FInventory Inventory;
    CHECK(Inventory.IsHotbarSlot(0));
    CHECK(Inventory.IsHotbarSlot(9));
    CHECK(!Inventory.IsHotbarSlot(10));
    CHECK(Inventory.IsBackpackSlot(10));
    CHECK(Inventory.IsBackpackSlot(49));
    CHECK(!Inventory.IsBackpackSlot(50));
}

TEST("s25.split_half_both_directions")
{
    FInventory Inventory;
    const std::uint16_t Ore = Id("magnetite_ore");   // stack 50
    const std::uint16_t Gear = Id("iron_gear"); // stack 100

    Inventory.SetSlot(10, Ore, 41);
    FInvResult Result = Inventory.PickUpHalf(10);
    CHECK(Result.bOk);
    CHECK_EQ(Result.Moved, 21);
    CHECK_EQ(Inventory.GetCursorStack().Count, 21);
    CHECK_EQ(Inventory.GetSlot(10).Count, 20);

    // 右键放下：向上取整的一半（21 -> 11），同物品合并。
    Result = Inventory.PlaceCursorHalf(10);
    CHECK(Result.bOk);
    CHECK_EQ(Result.Moved, 11);
    CHECK_EQ(Inventory.GetSlot(10).Count, 31);
    CHECK_EQ(Inventory.GetCursorStack().Count, 10);

    // 不同物品格：右键不拆别人的堆。
    Inventory.SetSlot(11, Gear, 5);
    CHECK(!Inventory.PlaceCursorHalf(11).bOk);
    CHECK_EQ(Inventory.GetSlot(11).Count, 5);

    CHECK_EQ(Inventory.ReturnCursorToInventory(), 10);
    CHECK(!Inventory.HasCursor());
    CHECK_EQ(Inventory.GetSlot(10).Count, 41);
}

TEST("s25.sort_backpack_type_name_count")
{
    FInventory Inventory;
    Inventory.SetSlot(0, Id("chest"), 5); // 快捷栏不能被排序动
    Inventory.SetSlot(10, Id("coal"), 50);
    Inventory.SetSlot(11, Id("assembler"), 3);
    Inventory.SetSlot(12, Id("iron_plate"), 40);
    Inventory.SetSlot(13, Id("circuit_board"), 20);
    Inventory.SetSlot(14, Id("iron_plate"), 30);

    const int32_t StackCount = Inventory.SortBackpack();
    CHECK_EQ(StackCount, 4); // 两个 iron_plate 合并成 70
    CHECK_EQ(Inventory.GetSlot(0).ItemId, Id("chest")); // 快捷栏原样
    CHECK_EQ(Inventory.GetSlot(0).Count, 5);

    // 类型序：Ore(coal) -> Material(iron_plate) -> Component(circuit_board) -> Building(assembler)
    CHECK_EQ(Inventory.GetSlot(10).ItemId, Id("coal"));
    CHECK_EQ(Inventory.GetSlot(11).ItemId, Id("iron_plate"));
    CHECK_EQ(Inventory.GetSlot(11).Count, 70);
    CHECK_EQ(Inventory.GetSlot(12).ItemId, Id("circuit_board"));
    CHECK_EQ(Inventory.GetSlot(13).ItemId, Id("assembler"));
    CHECK(Inventory.GetSlot(14).IsEmpty());

    // 数量多→少只影响同类同名的堆；再排一次必须幂等。
    const std::int32_t Second = Inventory.SortBackpack();
    CHECK_EQ(Second, 4);
    CHECK_EQ(Inventory.GetSlot(11).Count, 70);

    // 合并减少堆数：三个 40/30/20 的铁板 -> 一个 90。
    Inventory.Clear();
    Inventory.SetSlot(10, Id("iron_plate"), 40);
    Inventory.SetSlot(11, Id("iron_plate"), 30);
    Inventory.SetSlot(12, Id("iron_plate"), 20);
    CHECK_EQ(Inventory.SortBackpack(), 1);
    CHECK_EQ(Inventory.GetSlot(10).Count, 90);
    CHECK(Inventory.GetSlot(11).IsEmpty());
}

TEST("s25.filter_mapping")
{
    const std::uint16_t Plate = Id("iron_plate");
    const std::uint16_t Ore = Id("magnetite_ore");
    const std::uint16_t Assembler = Id("assembler");
    const std::uint16_t Research = Id("research_pack");

    CHECK(FInventory::MatchesFilter(Plate, FInvFilter::All));
    CHECK(FInventory::MatchesFilter(Plate, FInvFilter::Material));
    CHECK(!FInventory::MatchesFilter(Plate, FInvFilter::Building));
    CHECK(FInventory::MatchesFilter(Assembler, FInvFilter::Building));
    CHECK(!FInventory::MatchesFilter(Assembler, FInvFilter::Material));
    CHECK(FInventory::MatchesFilter(Research, FInvFilter::Tech));
    CHECK(!FInventory::MatchesFilter(Research, FInvFilter::Material));
    CHECK(!FInventory::MatchesFilter(Ore, FInvFilter::Tool));

    FInventory Inventory;
    Inventory.SetSlot(10, Ore, 50);
    Inventory.SetSlot(11, Plate, 40);
    Inventory.SetSlot(12, Id("circuit_board"), 20);
    Inventory.SetSlot(13, Assembler, 3);
    CHECK_EQ(Inventory.CountMatching(FInvFilter::All, true), 4);
    CHECK_EQ(Inventory.CountMatching(FInvFilter::Material, true), 3);
    CHECK_EQ(Inventory.CountMatching(FInvFilter::Building, true), 1);
    CHECK_EQ(Inventory.CountMatching(FInvFilter::Tech, true), 0);
    CHECK_EQ(Inventory.CountMatching(FInvFilter::Tool, true), 0);
}

TEST("s25.quick_move_and_save_cap")
{
    FInventory Inventory;
    // Shift：快捷栏 → 背包第一个空格。
    Inventory.SetSlot(0, Id("chest"), 4);
    const FInvResult Quick = Inventory.QuickMove(0);
    CHECK(Quick.bOk);
    CHECK(Inventory.GetSlot(0).IsEmpty());
    CHECK_EQ(Inventory.GetSlot(InventoryHotbarSlots).ItemId, Id("chest"));
    CHECK_EQ(Inventory.GetSlot(InventoryHotbarSlots).Count, 4);

    // 20 种不同物品：内存里 20 叠，AUR1 只持久化 18 叠。
    static const char* Keys[] = {
        "magnetite_ore", "chalcopyrite_ore", "coal", "stone", "monazite_ore", "oilsands",
        "iron_ingot", "copper_ingot", "steel_ingot", "iron_plate", "copper_plate",
        "steel_plate", "stone_brick", "rare_crystal", "iron_gear", "copper_cable",
        "circuit_board", "advanced_circuit", "electric_motor", "solid_fuel"};
    Inventory.Clear();
    for (int32_t Index = 0; Index < 20; ++Index)
    {
        CHECK(Inventory.SetSlot(InventoryHotbarSlots + Index, Id(Keys[Index]), 10));
    }
    CHECK_EQ(Inventory.UsedSlotCount(), 20);
    CHECK_EQ(Inventory.UnpersistedStackCount(), 2);

    std::array<World::Sim::ItemStack, InventorySaveSlots> Packed{};
    const int32_t Written = Inventory.PackInto(Packed);
    CHECK_EQ(Written, 18);
    CHECK_EQ(Packed[0].Count, 10);

    FInventory Restored;
    Restored.UnpackFrom(Packed, Written);
    CHECK_EQ(Restored.UsedSlotCount(), 18);
    CHECK_EQ(Restored.UnpersistedStackCount(), 0);
    CHECK(Restored.GetSlot(InventoryHotbarSlots + 18).IsEmpty());
}
