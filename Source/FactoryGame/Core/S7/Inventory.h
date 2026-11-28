// world - S7 背包（S25 起 50 格：快捷栏 10 + 背包 40，引擎无关）。
//
// 设计（game/11 实现方案 §6、§8；S25 戴森球式物品栏）：
//   - 槽位 0..9 = 快捷栏，10..49 = 背包；两段都允许空格，不做自动紧凑；
//   - 一种物品在一个槽位里最多叠 ItemDef::StackSize 件；
//   - 交互：左键拿起/放下（拖拽）、右键分半/放一半、Shift 快速移动、
//     背包排序（类型→名称→数量）、分类筛选谓词；双击/数字键由 UI 层负责；
//   - 与 S4 存档的桥接：AUR1 的 PlayerSave 固定 18 格，格式**不改**。
//     写存档只持久化前 InventorySaveSlots(=18) 叠；超出部分在内存里可用，
//     但重新读档会丢失（报告 R-S25-1 如实记录）。读档后放回前 N 格
//     （见 PackInto / UnpackFrom / UnpersistedStackCount）。
//
// 本文件不 include 任何 Unreal 头文件（game/12 §1 规则 7）。
#pragma once

#include "FactorySim/Core/Sim/Machine.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace World::Game
{

inline constexpr int32_t InventoryHotbarSlots = 10;
inline constexpr int32_t InventoryBackpackSlots = 40;
inline constexpr int32_t InventoryTotalSlots = InventoryHotbarSlots + InventoryBackpackSlots;

/// AUR1 存档格式（Save::MaxPlayerSlots）固定 18 格；S25 扩容不改存档格式。
inline constexpr int32_t InventorySaveSlots = 18;

/// S25 分类标签（全部 / 材料 / 建筑 / 工具 / 科技）。
/// 谓词放在引擎无关层，UI 与 ctest 用同一份映射。
enum class FInvFilter : std::uint8_t
{
    All = 0,
    Material = 1,
    Building = 2,
    Tool = 3,
    Tech = 4,
};

/// 一个背包格。Count == 0 时 ItemId 必须是 Data::InvalidId（由 FInventory 维护）。
struct FInvSlot
{
    std::uint16_t ItemId = Data::InvalidId;
    std::uint16_t Count = 0;

    bool IsEmpty() const noexcept
    {
        return ItemId == Data::InvalidId || Count == 0;
    }

    friend constexpr bool operator==(const FInvSlot&, const FInvSlot&) = default;
};

/// 一次背包操作的结果，给 UI/日志用（不参与模拟，不进存档）。
struct FInvResult
{
    bool bOk = false;
    int32_t Moved = 0;      // 移动/合并的件数
    const char* Reason = ""; // 失败原因（英文静态串，HUD 只用 ASCII）
};

class FInventory
{
public:
    static bool IsHotbarSlot(int32_t Slot) noexcept
    {
        return Slot >= 0 && Slot < InventoryHotbarSlots;
    }
    static bool IsBackpackSlot(int32_t Slot) noexcept
    {
        return Slot >= InventoryHotbarSlots && Slot < InventoryTotalSlots;
    }
    static bool IsValidSlot(int32_t Slot) noexcept
    {
        return Slot >= 0 && Slot < InventoryTotalSlots;
    }

    /// 物品的叠加上限；未知物品按 1 处理。
    static std::uint16_t StackSizeOf(std::uint16_t ItemId) noexcept;

    /// S25：分类标签谓词（全部/材料/建筑/工具/科技）。空物品视为匹配全部。
    static bool MatchesFilter(std::uint16_t ItemId, FInvFilter Filter) noexcept;
    /// S25：排序用的类型序（数据表 ItemCategory 的枚举序；未知物品排最后）。
    static int32_t CategoryRank(std::uint16_t ItemId) noexcept;

    void Clear() noexcept;

    const FInvSlot& GetSlot(int32_t Slot) const noexcept;
    /// 直接写入一个槽位（读档/测试/命令用）；越界或非法组合返回 false。
    bool SetSlot(int32_t Slot, std::uint16_t ItemId, std::uint16_t Count) noexcept;

    // ---- 批量增删（建造扣料、demo 起始物资） ----

    /// 加物品：先填已有同类堆，再从前往后找空格。返回实际加入件数。
    int32_t AddItem(std::uint16_t ItemId, int32_t Count) noexcept;
    int32_t CountOf(std::uint16_t ItemId) const noexcept;
    /// 从前到后扣物品；返回实际扣掉件数。
    int32_t RemoveItem(std::uint16_t ItemId, int32_t Count) noexcept;

    /// 材料是否够（Missing 返回每种缺多少，最多 4 种）。
    bool HasCosts(std::span<const Sim::ItemStack> Cost,
                  std::vector<Sim::ItemStack>* OutMissing = nullptr) const;
    /// 扣材料；不够时**不改动**背包并返回 false。
    bool ConsumeCosts(std::span<const Sim::ItemStack> Cost);

    // ---- 光标堆 / 交互 ----

    bool HasCursor() const noexcept
    {
        return !Cursor.IsEmpty();
    }
    const FInvSlot& GetCursorStack() const noexcept
    {
        return Cursor;
    }
    /// 把光标上的东西塞回背包（放不下就留在光标上）。
    int32_t ReturnCursorToInventory() noexcept;

    /// 左键：把整格拿到光标上（光标必须为空）。
    FInvResult PickUpAll(int32_t Slot) noexcept;
    /// 右键：拿一半（向上取整）到光标上。
    FInvResult PickUpHalf(int32_t Slot) noexcept;
    /// 左键放下：整堆合并/交换；bOne=true（旧右键语义）只放 1 件。
    FInvResult PlaceCursor(int32_t Slot, bool bOne = false) noexcept;
    /// S25 右键：放下一半（向上取整；同物品可合并，空槽直接放一半）。
    FInvResult PlaceCursorHalf(int32_t Slot) noexcept;
    /// 拖拽放下：把 SourceSlot 的整格合并到 TargetSlot（交换/合并）。
    FInvResult DropOn(int32_t SourceSlot, int32_t TargetSlot) noexcept;
    /// Shift+左键：在快捷栏与背包之间快速移动整格。
    FInvResult QuickMove(int32_t Slot) noexcept;

    // ---- S25 排序 / 筛选 ----

    /// 背包 40 格排序：合并同类堆后按「类型→名称→数量(多→少)」重排；
    /// 快捷栏 0..9 不动，光标堆不动。返回排序后背包非空格数。
    int32_t SortBackpack() noexcept;

    /// 分类筛选命中统计（空物品不计）。
    int32_t CountMatching(FInvFilter Filter, bool bBackpackOnly = true) const noexcept;

    // ---- 与 S4 存档 / HUD 的桥接 ----

    /// 统计非空格数（= S4 SlotCount 的上限来源）。
    int32_t UsedSlotCount() const noexcept;
    /// 超出 AUR1 18 格存档上限、本次读档会丢失的堆数（0 = 全部可持久化）。
    int32_t UnpersistedStackCount() const noexcept
    {
        const int32_t Used = UsedSlotCount();
        return Used > InventorySaveSlots ? Used - InventorySaveSlots : 0;
    }
    /// 紧凑成前缀（快捷栏在前、背包在后），最多写 InventorySaveSlots 格；
    /// 返回实际写入格数（= min(UsedSlotCount, 18)）。Out 剩余格清空。
    int32_t PackInto(std::array<Sim::ItemStack, InventorySaveSlots>& Out) const noexcept;
    /// 从存档的前缀恢复到槽位（空格补 InvalidId），其余 50 格清空。
    void UnpackFrom(const std::array<Sim::ItemStack, InventorySaveSlots>& In, int32_t SlotCount);

    /// 测试/日志用："0:iron_plate x12" 或 "0:--"。
    std::string FormatSlot(int32_t Slot) const;
    std::string FormatSummary() const;

private:
    static std::uint16_t TotalOfSlot(const FInvSlot& Slot) noexcept
    {
        return Slot.IsEmpty() ? 0 : Slot.Count;
    }
    /// 往一个格子里塞 Count 件（只合并已有堆，不放新格）；返回塞入件数。
    int32_t MergeInto(int32_t Slot, std::uint16_t ItemId, int32_t Count) noexcept;

    std::array<FInvSlot, InventoryTotalSlots> Slots{};
    FInvSlot Cursor{};
};

} // namespace World::Game
