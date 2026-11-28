// world - 太空 Phase 2 预写：地面货运链路实现（S23）。
#include "FactoryGame/Core/Space/SpaceCargoLink.h"

#include <algorithm>
#include <cstddef>

namespace World::Space
{
namespace
{

constexpr std::uint64_t CargoFnvOffsetBasis = 14695981039346656037ull;
constexpr std::uint64_t CargoFnvPrime = 1099511628211ull;

void CargoMix(std::uint64_t& Hash, std::uint64_t Value) noexcept
{
    Hash ^= Value;
    Hash *= CargoFnvPrime;
}

} // namespace

std::int32_t SpaceGroundStock::CountOf(std::uint16_t ItemId) const noexcept
{
    std::int32_t Total = 0;
    for (std::uint8_t Index = 0; Index < Count; ++Index)
    {
        if (Slots[Index].ItemId == ItemId)
        {
            Total += Slots[Index].Count;
        }
    }
    return Total;
}

std::int32_t SpaceGroundStock::Total() const noexcept
{
    std::int32_t Total = 0;
    for (std::uint8_t Index = 0; Index < Count; ++Index)
    {
        Total += Slots[Index].Count;
    }
    return Total;
}

std::int32_t SpaceGroundStock::Add(std::uint16_t ItemId, std::int32_t InCount) noexcept
{
    if (ItemId == InvalidSpaceItemId || InCount <= 0)
    {
        return 0;
    }
    std::int32_t Remaining = InCount;
    std::int32_t Added = 0;

    // 先填已有同类槽。
    for (std::uint8_t Index = 0; Index < Count && Remaining > 0; ++Index)
    {
        ItemStack& Stack = Slots[Index];
        if (Stack.ItemId != ItemId)
        {
            continue;
        }
        const std::int32_t Room = MaxGroundStockPerType - Stack.Count;
        const std::int32_t Take = std::min(Room, Remaining);
        if (Take > 0)
        {
            Stack.Count = static_cast<std::uint16_t>(Stack.Count + Take);
            Remaining -= Take;
            Added += Take;
        }
    }
    // 再开新槽（同一种物品可以占多个槽，与 SpaceWorld::AddItem 一致）。
    while (Remaining > 0 && Count < MaxGroundStockTypes)
    {
        const std::int32_t Take = std::min(Remaining, MaxGroundStockPerType);
        Slots[Count].ItemId = ItemId;
        Slots[Count].Count = static_cast<std::uint16_t>(Take);
        ++Count;
        Remaining -= Take;
        Added += Take;
    }
    return Added;
}

std::int32_t SpaceGroundStock::Remove(std::uint16_t ItemId, std::int32_t InCount) noexcept
{
    if (ItemId == InvalidSpaceItemId || InCount <= 0)
    {
        return 0;
    }
    std::int32_t Remaining = InCount;
    std::int32_t Removed = 0;
    for (std::uint8_t Index = 0; Index < Count && Remaining > 0; ++Index)
    {
        ItemStack& Stack = Slots[Index];
        if (Stack.ItemId != ItemId)
        {
            continue;
        }
        const std::int32_t Take = std::min(static_cast<std::int32_t>(Stack.Count), Remaining);
        Stack.Count = static_cast<std::uint16_t>(Stack.Count - Take);
        Remaining -= Take;
        Removed += Take;
    }

    // 稳定压缩：保留剩余槽的相对顺序。
    std::uint8_t WriteIndex = 0;
    for (std::uint8_t ReadIndex = 0; ReadIndex < Count; ++ReadIndex)
    {
        if (Slots[ReadIndex].Count == 0)
        {
            continue;
        }
        if (WriteIndex != ReadIndex)
        {
            Slots[WriteIndex] = Slots[ReadIndex];
        }
        ++WriteIndex;
    }
    for (std::uint8_t Index = WriteIndex; Index < Count; ++Index)
    {
        Slots[Index] = ItemStack{};
    }
    Count = WriteIndex;
    return Removed;
}

SpaceCargoResult SpaceCargoLink::LoadIntoLaunchSite(SpaceWorld& World, SpaceNodeId Site,
                                                    std::uint16_t ItemId,
                                                    std::uint16_t InCount) noexcept
{
    SpaceCargoResult Result;
    const SpaceNode* SiteNode = World.FindNode(Site);
    if (SiteNode == nullptr)
    {
        Result.Error = "launch site does not exist";
        return Result;
    }
    if (SiteNode->Kind != NodeKind::LaunchSite)
    {
        Result.Error = "cargo can only be loaded into a launch site";
        return Result;
    }
    if (ItemId == InvalidSpaceItemId || InCount == 0)
    {
        Result.Error = "invalid cargo";
        return Result;
    }
    if (Ground.CountOf(ItemId) < static_cast<std::int32_t>(InCount))
    {
        Result.Error = "not enough ground stock";
        return Result;
    }

    const std::int32_t Added = World.DepositToNode(Site, ItemId, InCount);
    if (Added <= 0)
    {
        Result.Error = "launch site storage is full";
        return Result;
    }
    // 只从地面扣除真正进了节点的那部分：放不下时地面保留剩余，不丢货。
    const std::int32_t Removed = Ground.Remove(ItemId, Added);
    Result.Loaded = static_cast<std::uint16_t>(std::min(Removed, Added));
    Result.bOk = Result.Loaded > 0;
    Result.Error = Result.bOk ? "" : "ground stock did not change";
    return Result;
}

SpaceCargoResult SpaceCargoLink::LaunchFromGround(SpaceWorld& World, SpaceNodeId Site,
                                                  SpaceNodeId To, std::uint16_t ItemId,
                                                  std::uint16_t InCount)
{
    SpaceCargoResult Result;
    if (World.FindNode(Site) == nullptr || World.FindNode(To) == nullptr)
    {
        Result.Error = "launch endpoint does not exist";
        return Result;
    }
    if (ItemId == InvalidSpaceItemId || InCount == 0)
    {
        Result.Error = "invalid cargo";
        return Result;
    }

    // 1) 装货：地面库存够就搬进发射台（节点里已有的货同样参与这次发射）。
    const std::int32_t Needed = static_cast<std::int32_t>(InCount);
    const SpaceNode* SiteNode = World.FindNode(Site);
    const std::int32_t AlreadyLoaded = SiteNode->CountItem(ItemId);
    if (AlreadyLoaded < Needed && Ground.CountOf(ItemId) > 0)
    {
        const std::int32_t StillNeeded = Needed - AlreadyLoaded;
        const std::int32_t FromGround =
            std::min(StillNeeded, Ground.CountOf(ItemId));
        const SpaceCargoResult Load = LoadIntoLaunchSite(
            World, Site, ItemId,
            static_cast<std::uint16_t>(std::min<std::int32_t>(FromGround, 0xFFFF)));
        if (!Load.bOk)
        {
            Result.Error = Load.Error;
            return Result;
        }
        Result.Loaded = Load.Loaded;
    }

    const SpaceNode* Reloaded = World.FindNode(Site);
    if (Reloaded == nullptr || Reloaded->CountItem(ItemId) < Needed)
    {
        Result.Error = "launch site does not hold enough cargo";
        return Result;
    }

    // 2) 点火：入队 + 走一个 tick（扣货/扣燃料/扣电/航班走第 1 格）。
    World.Enqueue(SpaceCommand::Launch(Site, To, ItemId, InCount));
    World.Tick();
    const std::vector<SpaceCommandResult>& Results = World.LastCommandResults();
    if (Results.empty())
    {
        Result.Error = "launch command was not applied";
        return Result;
    }
    const SpaceCommandResult& Applied = Results.back();
    Result.bOk = Applied.bOk;
    Result.Error = Applied.bOk ? "" : Applied.Error;
    Result.Launched = Applied.bOk ? Applied.Command.Count : 0;
    return Result;
}

std::uint64_t SpaceCargoLink::GroundChecksum() const noexcept
{
    std::uint64_t Hash = CargoFnvOffsetBasis;
    CargoMix(Hash, Ground.Count);
    for (std::uint8_t Index = 0; Index < Ground.Count; ++Index)
    {
        CargoMix(Hash, Ground.Slots[Index].ItemId);
        CargoMix(Hash, Ground.Slots[Index].Count);
    }
    return Hash;
}

} // namespace World::Space
