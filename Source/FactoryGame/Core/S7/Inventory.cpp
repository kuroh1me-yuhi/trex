// world - S7 背包实现（S25：10 快捷栏 + 40 背包，排序/分类/半放）。
#include "FactoryGame/Core/S7/Inventory.h"

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace World::Game
{
namespace
{

constexpr const char* ReasonBadSlot = "invalid slot";

std::string_view ItemNameOf(std::uint16_t ItemId) noexcept
{
    if (const Data::ItemDef* Def = Sim::LookupItem(ItemId); Def != nullptr)
    {
        return Def->Name;
    }
    return {};
}

void WriteFilled(FInvSlot& Slot, std::uint16_t ItemId, std::uint16_t Count) noexcept
{
    if (Count == 0)
    {
        Slot.ItemId = Data::InvalidId;
        Slot.Count = 0;
        return;
    }
    Slot.ItemId = ItemId;
    Slot.Count = Count;
}

} // namespace

std::uint16_t FInventory::StackSizeOf(std::uint16_t ItemId) noexcept
{
    if (const Data::ItemDef* Def = Sim::LookupItem(ItemId))
    {
        return Def->StackSize == 0 ? 1 : Def->StackSize;
    }
    return 1;
}

bool FInventory::MatchesFilter(std::uint16_t ItemId, FInvFilter Filter) noexcept
{
    if (Filter == FInvFilter::All || ItemId == Data::InvalidId)
    {
        return true;
    }
    const Data::ItemDef* Def = Sim::LookupItem(ItemId);
    if (Def == nullptr)
    {
        return false;
    }
    switch (Filter)
    {
    case FInvFilter::Material:
        // 矿物/锭/材料/零件/组件/燃料/流体 → 材料标签。
        return Def->Category != Data::ItemCategory::Building &&
               Def->Category != Data::ItemCategory::Research;
    case FInvFilter::Building:
        return Def->Category == Data::ItemCategory::Building;
    case FInvFilter::Tool:
        // 当前数据表没有 tool 类物品；保留标签，未来加 ItemCategory::Tool 时生效。
        return false;
    case FInvFilter::Tech:
        return Def->Category == Data::ItemCategory::Research;
    default:
        return true;
    }
}

int32_t FInventory::CategoryRank(std::uint16_t ItemId) noexcept
{
    if (const Data::ItemDef* Def = Sim::LookupItem(ItemId))
    {
        return static_cast<int32_t>(Def->Category);
    }
    return 0x7fffffff;
}

void FInventory::Clear() noexcept
{
    for (FInvSlot& Slot : Slots)
    {
        Slot = FInvSlot{};
    }
    Cursor = FInvSlot{};
}

const FInvSlot& FInventory::GetSlot(int32_t Slot) const noexcept
{
    static const FInvSlot EmptySlot{};
    return IsValidSlot(Slot) ? Slots[static_cast<std::size_t>(Slot)] : EmptySlot;
}

bool FInventory::SetSlot(int32_t Slot, std::uint16_t ItemId, std::uint16_t Count) noexcept
{
    if (!IsValidSlot(Slot))
    {
        return false;
    }
    if (Count == 0)
    {
        Slots[static_cast<std::size_t>(Slot)] = FInvSlot{};
        return true;
    }
    if (ItemId == Data::InvalidId || Sim::LookupItem(ItemId) == nullptr || Count > StackSizeOf(ItemId))
    {
        return false;
    }
    Slots[static_cast<std::size_t>(Slot)] = FInvSlot{ItemId, Count};
    return true;
}

int32_t FInventory::MergeInto(int32_t Slot, std::uint16_t ItemId, int32_t Count) noexcept
{
    if (!IsValidSlot(Slot) || Count <= 0)
    {
        return 0;
    }
    FInvSlot& Target = Slots[static_cast<std::size_t>(Slot)];
    if (Target.IsEmpty() || Target.ItemId != ItemId)
    {
        return 0;
    }
    const std::int32_t Room = static_cast<std::int32_t>(StackSizeOf(ItemId)) -
                              static_cast<std::int32_t>(Target.Count);
    const std::int32_t Take = std::min(Room, Count);
    if (Take <= 0)
    {
        return 0;
    }
    Target.Count = static_cast<std::uint16_t>(Target.Count + Take);
    return Take;
}

int32_t FInventory::AddItem(std::uint16_t ItemId, int32_t Count) noexcept
{
    if (ItemId == Data::InvalidId || Sim::LookupItem(ItemId) == nullptr || Count <= 0)
    {
        return 0;
    }

    const std::uint16_t Stack = StackSizeOf(ItemId);
    int32_t Remaining = Count;

    // 1) 先填已有同类堆（快捷栏优先），避免背包被拆成很多小堆。
    for (int32_t Slot = 0; Slot < InventoryTotalSlots && Remaining > 0; ++Slot)
    {
        Remaining -= MergeInto(Slot, ItemId, Remaining);
    }
    // 2) 再找空格（从前往后）。
    for (int32_t Slot = 0; Slot < InventoryTotalSlots && Remaining > 0; ++Slot)
    {
        FInvSlot& Target = Slots[static_cast<std::size_t>(Slot)];
        if (!Target.IsEmpty())
        {
            continue;
        }
        const std::int32_t Take = std::min<std::int32_t>(Remaining, Stack);
        WriteFilled(Target, ItemId, static_cast<std::uint16_t>(Take));
        Remaining -= Take;
    }
    return Count - Remaining;
}

int32_t FInventory::CountOf(std::uint16_t ItemId) const noexcept
{
    if (ItemId == Data::InvalidId)
    {
        return 0;
    }
    int32_t Total = 0;
    for (const FInvSlot& Slot : Slots)
    {
        if (!Slot.IsEmpty() && Slot.ItemId == ItemId)
        {
            Total += Slot.Count;
        }
    }
    return Total;
}

int32_t FInventory::RemoveItem(std::uint16_t ItemId, int32_t Count) noexcept
{
    if (ItemId == Data::InvalidId || Count <= 0)
    {
        return 0;
    }
    int32_t Remaining = Count;
    for (int32_t Slot = 0; Slot < InventoryTotalSlots && Remaining > 0; ++Slot)
    {
        FInvSlot& Target = Slots[static_cast<std::size_t>(Slot)];
        if (Target.IsEmpty() || Target.ItemId != ItemId)
        {
            continue;
        }
        const std::int32_t Take = std::min<std::int32_t>(Remaining, Target.Count);
        Target.Count = static_cast<std::uint16_t>(Target.Count - Take);
        Remaining -= Take;
        if (Target.Count == 0)
        {
            Target = FInvSlot{};
        }
    }
    return Count - Remaining;
}

bool FInventory::HasCosts(std::span<const Sim::ItemStack> Cost,
                          std::vector<Sim::ItemStack>* OutMissing) const
{
    bool bOk = true;
    for (const Sim::ItemStack& Part : Cost)
    {
        if (Part.ItemId == Data::InvalidId || Part.Count == 0)
        {
            continue;
        }
        const std::int32_t Have = CountOf(Part.ItemId);
        if (Have < static_cast<std::int32_t>(Part.Count))
        {
            bOk = false;
            if (OutMissing != nullptr)
            {
                OutMissing->push_back(Sim::ItemStack{
                    Part.ItemId, static_cast<std::uint16_t>(Part.Count - Have)});
            }
        }
    }
    return bOk;
}

bool FInventory::ConsumeCosts(std::span<const Sim::ItemStack> Cost)
{
    std::vector<Sim::ItemStack> Missing;
    if (!HasCosts(Cost, &Missing))
    {
        return false;
    }
    for (const Sim::ItemStack& Part : Cost)
    {
        if (Part.ItemId == Data::InvalidId || Part.Count == 0)
        {
            continue;
        }
        RemoveItem(Part.ItemId, Part.Count);
    }
    return true;
}

int32_t FInventory::ReturnCursorToInventory() noexcept
{
    if (Cursor.IsEmpty())
    {
        return 0;
    }
    const int32_t Returned = AddItem(Cursor.ItemId, Cursor.Count);
    Cursor.Count = static_cast<std::uint16_t>(Cursor.Count - Returned);
    if (Cursor.Count == 0)
    {
        Cursor = FInvSlot{};
    }
    return Returned;
}

FInvResult FInventory::PickUpAll(int32_t Slot) noexcept
{
    if (!IsValidSlot(Slot))
    {
        return FInvResult{false, 0, ReasonBadSlot};
    }
    if (HasCursor())
    {
        return FInvResult{false, 0, "cursor not empty"};
    }
    FInvSlot& Source = Slots[static_cast<std::size_t>(Slot)];
    if (Source.IsEmpty())
    {
        return FInvResult{false, 0, "empty slot"};
    }
    Cursor = Source;
    Source = FInvSlot{};
    return FInvResult{true, Cursor.Count, ""};
}

FInvResult FInventory::PickUpHalf(int32_t Slot) noexcept
{
    if (!IsValidSlot(Slot))
    {
        return FInvResult{false, 0, ReasonBadSlot};
    }
    if (HasCursor())
    {
        return FInvResult{false, 0, "cursor not empty"};
    }
    FInvSlot& Source = Slots[static_cast<std::size_t>(Slot)];
    if (Source.IsEmpty())
    {
        return FInvResult{false, 0, "empty slot"};
    }
    const std::uint16_t Half =
        static_cast<std::uint16_t>((static_cast<std::uint32_t>(Source.Count) + 1u) / 2u);
    Cursor = FInvSlot{Source.ItemId, Half};
    Source.Count = static_cast<std::uint16_t>(Source.Count - Half);
    if (Source.Count == 0)
    {
        Source = FInvSlot{};
    }
    return FInvResult{true, Half, ""};
}

FInvResult FInventory::PlaceCursor(int32_t Slot, bool bOne) noexcept
{
    if (!IsValidSlot(Slot))
    {
        return FInvResult{false, 0, ReasonBadSlot};
    }
    if (Cursor.IsEmpty())
    {
        return FInvResult{false, 0, "cursor empty"};
    }

    FInvSlot& Target = Slots[static_cast<std::size_t>(Slot)];
    const std::uint16_t Stack = StackSizeOf(Cursor.ItemId);

    if (Target.IsEmpty())
    {
        const std::int32_t Place =
            std::min<std::int32_t>(bOne ? 1 : Cursor.Count, Stack);
        Target = FInvSlot{Cursor.ItemId, static_cast<std::uint16_t>(Place)};
        Cursor.Count = static_cast<std::uint16_t>(Cursor.Count - Place);
        if (Cursor.Count == 0)
        {
            Cursor = FInvSlot{};
        }
        return FInvResult{true, Place, ""};
    }

    if (Target.ItemId == Cursor.ItemId)
    {
        const std::int32_t Room = static_cast<std::int32_t>(Stack) - Target.Count;
        if (Room <= 0)
        {
            return FInvResult{false, 0, "stack full"};
        }
        const std::int32_t Place = std::min<std::int32_t>(bOne ? 1 : Cursor.Count, Room);
        Target.Count = static_cast<std::uint16_t>(Target.Count + Place);
        Cursor.Count = static_cast<std::uint16_t>(Cursor.Count - Place);
        if (Cursor.Count == 0)
        {
            Cursor = FInvSlot{};
        }
        return FInvResult{true, Place, ""};
    }

    // 不同物品：只有「整堆放下」才交换（右键放 1 件时不拆别人的堆）。
    if (bOne)
    {
        return FInvResult{false, 0, "different item"};
    }
    const FInvSlot Previous = Target;
    Target = Cursor;
    Cursor = Previous;
    return FInvResult{true, Target.Count, "swapped"};
}

FInvResult FInventory::PlaceCursorHalf(int32_t Slot) noexcept
{
    if (!IsValidSlot(Slot))
    {
        return FInvResult{false, 0, ReasonBadSlot};
    }
    if (Cursor.IsEmpty())
    {
        return FInvResult{false, 0, "cursor empty"};
    }

    FInvSlot& Target = Slots[static_cast<std::size_t>(Slot)];
    const std::uint16_t Stack = StackSizeOf(Cursor.ItemId);
    // DSP 右键：从光标堆里放下一半（向上取整），同物品优先合并。
    const std::int32_t Half =
        static_cast<std::int32_t>((static_cast<std::uint32_t>(Cursor.Count) + 1u) / 2u);
    if (!Target.IsEmpty() && Target.ItemId != Cursor.ItemId)
    {
        return FInvResult{false, 0, "different item"};
    }
    const std::int32_t Room =
        Target.IsEmpty() ? static_cast<std::int32_t>(Stack)
                         : static_cast<std::int32_t>(Stack) - static_cast<std::int32_t>(Target.Count);
    const std::int32_t Place = std::min(Half, Room);
    if (Place <= 0)
    {
        return FInvResult{false, 0, "stack full"};
    }
    if (Target.IsEmpty())
    {
        Target = FInvSlot{Cursor.ItemId, static_cast<std::uint16_t>(Place)};
    }
    else
    {
        Target.Count = static_cast<std::uint16_t>(Target.Count + Place);
    }
    Cursor.Count = static_cast<std::uint16_t>(Cursor.Count - Place);
    if (Cursor.Count == 0)
    {
        Cursor = FInvSlot{};
    }
    return FInvResult{true, Place, ""};
}

FInvResult FInventory::DropOn(int32_t SourceSlot, int32_t TargetSlot) noexcept
{
    if (!IsValidSlot(SourceSlot) || !IsValidSlot(TargetSlot))
    {
        return FInvResult{false, 0, ReasonBadSlot};
    }
    if (SourceSlot == TargetSlot)
    {
        return FInvResult{true, 0, ""};
    }

    FInvSlot& Source = Slots[static_cast<std::size_t>(SourceSlot)];
    FInvSlot& Target = Slots[static_cast<std::size_t>(TargetSlot)];
    if (Source.IsEmpty())
    {
        return FInvResult{false, 0, "empty slot"};
    }

    if (Target.IsEmpty())
    {
        const std::uint16_t Count = Source.Count;
        Target = Source;
        Source = FInvSlot{};
        return FInvResult{true, Count, ""};
    }

    if (Target.ItemId == Source.ItemId)
    {
        const std::int32_t Room = static_cast<std::int32_t>(StackSizeOf(Source.ItemId)) - Target.Count;
        const std::int32_t Move = std::min<std::int32_t>(Room, Source.Count);
        if (Move <= 0)
        {
            return FInvResult{false, 0, "stack full"};
        }
        Target.Count = static_cast<std::uint16_t>(Target.Count + Move);
        Source.Count = static_cast<std::uint16_t>(Source.Count - Move);
        if (Source.Count == 0)
        {
            Source = FInvSlot{};
        }
        return FInvResult{true, Move, ""};
    }

    std::swap(Source, Target);
    return FInvResult{true, Target.Count, "swapped"};
}

FInvResult FInventory::QuickMove(int32_t Slot) noexcept
{
    if (!IsValidSlot(Slot))
    {
        return FInvResult{false, 0, ReasonBadSlot};
    }
    FInvSlot& Source = Slots[static_cast<std::size_t>(Slot)];
    if (Source.IsEmpty())
    {
        return FInvResult{false, 0, "empty slot"};
    }

    const int32_t Begin = IsHotbarSlot(Slot) ? InventoryHotbarSlots : 0;
    const int32_t End = IsHotbarSlot(Slot) ? InventoryTotalSlots : InventoryHotbarSlots;
    const std::uint16_t ItemId = Source.ItemId;
    const std::int32_t Original = Source.Count;
    std::int32_t Remaining = Original;

    for (int32_t Target = Begin; Target < End && Remaining > 0; ++Target)
    {
        Remaining -= MergeInto(Target, ItemId, Remaining);
    }
    for (int32_t Target = Begin; Target < End && Remaining > 0; ++Target)
    {
        FInvSlot& TargetSlot = Slots[static_cast<std::size_t>(Target)];
        if (!TargetSlot.IsEmpty())
        {
            continue;
        }
        const std::int32_t Take =
            std::min<std::int32_t>(Remaining, static_cast<std::int32_t>(StackSizeOf(ItemId)));
        TargetSlot = FInvSlot{ItemId, static_cast<std::uint16_t>(Take)};
        Remaining -= Take;
    }

    Source.Count = static_cast<std::uint16_t>(Remaining);
    if (Source.Count == 0)
    {
        Source = FInvSlot{};
    }
    const int32_t Moved = Original - Remaining;
    return FInvResult{Moved > 0, Moved, Moved > 0 ? "" : "no room in target section"};
}

int32_t FInventory::SortBackpack() noexcept
{
    struct FEntry
    {
        std::uint16_t ItemId = Data::InvalidId;
        int32_t Total = 0;
    };

    // 1) 合并背包 40 格的同类堆（快捷栏 0..9 与光标堆不动）。
    std::vector<FEntry> Entries;
    Entries.reserve(static_cast<std::size_t>(InventoryBackpackSlots));
    for (int32_t Slot = InventoryHotbarSlots; Slot < InventoryTotalSlots; ++Slot)
    {
        const FInvSlot& Source = Slots[static_cast<std::size_t>(Slot)];
        if (Source.IsEmpty())
        {
            continue;
        }
        auto It = std::find_if(Entries.begin(), Entries.end(),
                               [&Source](const FEntry& Entry) { return Entry.ItemId == Source.ItemId; });
        if (It == Entries.end())
        {
            Entries.push_back(FEntry{Source.ItemId, static_cast<int32_t>(Source.Count)});
        }
        else
        {
            It->Total += static_cast<int32_t>(Source.Count);
        }
    }

    // 2) 类型（ItemCategory 枚举序）→ 名称（UTF-8 字节序）→ 数量多→少。
    std::sort(Entries.begin(), Entries.end(), [](const FEntry& Left, const FEntry& Right)
    {
        const int32_t LeftRank = CategoryRank(Left.ItemId);
        const int32_t RightRank = CategoryRank(Right.ItemId);
        if (LeftRank != RightRank)
        {
            return LeftRank < RightRank;
        }
        const std::string_view LeftName = ItemNameOf(Left.ItemId);
        const std::string_view RightName = ItemNameOf(Right.ItemId);
        if (LeftName != RightName)
        {
            return LeftName < RightName;
        }
        if (Left.Total != Right.Total)
        {
            return Left.Total > Right.Total;
        }
        return Left.ItemId < Right.ItemId;
    });

    // 3) 清空背包后按排序结果重新分堆（每种物品尽量叠满）。
    for (int32_t Slot = InventoryHotbarSlots; Slot < InventoryTotalSlots; ++Slot)
    {
        Slots[static_cast<std::size_t>(Slot)] = FInvSlot{};
    }
    int32_t Write = InventoryHotbarSlots;
    for (const FEntry& Entry : Entries)
    {
        const std::uint16_t Stack = StackSizeOf(Entry.ItemId);
        int32_t Remaining = Entry.Total;
        while (Remaining > 0 && Write < InventoryTotalSlots)
        {
            const int32_t Take = std::min<std::int32_t>(Remaining, Stack);
            Slots[static_cast<std::size_t>(Write)] =
                FInvSlot{Entry.ItemId, static_cast<std::uint16_t>(Take)};
            Remaining -= Take;
            ++Write;
        }
    }
    return Write - InventoryHotbarSlots;
}

int32_t FInventory::CountMatching(FInvFilter Filter, bool bBackpackOnly) const noexcept
{
    const int32_t Begin = bBackpackOnly ? InventoryHotbarSlots : 0;
    int32_t Count = 0;
    for (int32_t Slot = Begin; Slot < InventoryTotalSlots; ++Slot)
    {
        const FInvSlot& Data = Slots[static_cast<std::size_t>(Slot)];
        if (!Data.IsEmpty() && MatchesFilter(Data.ItemId, Filter))
        {
            ++Count;
        }
    }
    return Count;
}

int32_t FInventory::UsedSlotCount() const noexcept
{
    int32_t Used = 0;
    for (const FInvSlot& Slot : Slots)
    {
        Used += Slot.IsEmpty() ? 0 : 1;
    }
    return Used;
}

int32_t FInventory::PackInto(std::array<Sim::ItemStack, InventorySaveSlots>& Out) const noexcept
{
    Out.fill(Sim::ItemStack{});
    int32_t Written = 0;
    for (const FInvSlot& Slot : Slots)
    {
        if (Slot.IsEmpty() || Written >= InventorySaveSlots)
        {
            continue;
        }
        Out[static_cast<std::size_t>(Written)] = Sim::ItemStack{Slot.ItemId, Slot.Count};
        ++Written;
    }
    return Written;
}

void FInventory::UnpackFrom(const std::array<Sim::ItemStack, InventorySaveSlots>& In,
                            int32_t SlotCount)
{
    Clear();
    const int32_t Clamped = std::clamp<int32_t>(SlotCount, 0, InventorySaveSlots);
    for (int32_t Index = 0; Index < Clamped; ++Index)
    {
        const Sim::ItemStack& Stack = In[static_cast<std::size_t>(Index)];
        if (Stack.ItemId == Data::InvalidId || Stack.Count == 0)
        {
            continue;
        }
        SetSlot(Index, Stack.ItemId, Stack.Count);
    }
}

std::string FInventory::FormatSlot(int32_t Slot) const
{
    if (!IsValidSlot(Slot))
    {
        return "??";
    }
    const FInvSlot& Value = Slots[static_cast<std::size_t>(Slot)];
    if (Value.IsEmpty())
    {
        return std::to_string(Slot) + ":--";
    }
    const Data::ItemDef* Def = Sim::LookupItem(Value.ItemId);
    const std::string Key = Def != nullptr ? std::string(Def->Key) : std::string("item");
    return std::to_string(Slot) + ":" + Key + " x" + std::to_string(Value.Count);
}

std::string FInventory::FormatSummary() const
{
    std::string Text;
    for (int32_t Slot = 0; Slot < InventoryTotalSlots; ++Slot)
    {
        if (Slots[static_cast<std::size_t>(Slot)].IsEmpty())
        {
            continue;
        }
        if (!Text.empty())
        {
            Text += ' ';
        }
        Text += FormatSlot(Slot);
    }
    if (HasCursor())
    {
        const Data::ItemDef* Def = Sim::LookupItem(Cursor.ItemId);
        Text += " cursor=" + std::string(Def != nullptr ? Def->Key : "item") + " x" +
                std::to_string(Cursor.Count);
    }
    return Text.empty() ? std::string("empty") : Text;
}

} // namespace World::Game
