// world - 存档数据字典与运行时 Data 表之间的稳定 ID 映射（S4）。
//
// 文件里所有 DefId/RecipeId/ItemId/TechId 都是「数据字典下标」，不是 JSON 数组下标，
// 也不是当前编译进程序的 Data::*Def::Id。写档时把当前 ID 映射成字典下标；读档时按
// 字典里的字符串 Key 查回当前 ID。这样 S1 数据表顺序变化不会让旧存档错位。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySave/Core/SaveFormat.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace World::Save
{

/// 改名前的物品 Key → 当前 Key（清单第 4 项 GTNH 矿种改名）。
///
/// 旧存档的数据字典里存的是改名前的 Key（`iron_ore` 等），如果直接按当前数据表查找
/// 会整份存档被拒。这里给出别名，读档方向先解析别名再查当前 ID；返回空表示没有别名。
/// 等 `Art/Icons` 按新 Key 重新生成、旧存档不再需要兼容时可以删掉本表。
std::string_view LegacyItemKeyAlias(std::string_view Key);

/// 写档用：当前 Data ID → 文件内字典下标。
struct SaveWriteIdMap
{
    std::vector<std::uint16_t> ItemToSaved;
    std::vector<std::uint16_t> MachineToSaved;
    std::vector<std::uint16_t> RecipeToSaved;
    std::vector<std::uint16_t> TechToSaved;

    void Reset()
    {
        ItemToSaved.assign(65536u, Data::InvalidId);
        MachineToSaved.assign(65536u, Data::InvalidId);
        RecipeToSaved.assign(65536u, Data::InvalidId);
        TechToSaved.assign(65536u, Data::InvalidId);
    }
};

/// 读档用：文件内字典下标 → 当前 Data ID。
struct SaveReadIdMap
{
    std::vector<std::uint16_t> ItemFromSaved;
    std::vector<std::uint16_t> MachineFromSaved;
    std::vector<std::uint16_t> RecipeFromSaved;
    std::vector<std::uint16_t> TechFromSaved;
};

/// 检查字典的基本形状（数量、空 Key、重复 Key）。
bool ValidateSaveDictionary(const SaveDataDictionary& Dictionary, std::string* OutError = nullptr);

/// 写档方向：字典里每个 Key 必须能在当前数据表中找到；同一个当前 ID 不能出现两次。
bool BuildWriteIdMap(const SaveDataDictionary& Dictionary,
                     SaveWriteIdMap& OutMap,
                     std::string* OutError = nullptr);

/// 读档方向：按 Key 查当前数据表；任何 Key 找不到都拒绝整份存档（不静默丢机器）。
bool BuildReadIdMap(const SaveDataDictionary& Dictionary,
                    SaveReadIdMap& OutMap,
                    std::string* OutError = nullptr);

/// 当前 ID → 文件下标；InvalidId 原样保留。
bool MapWriteId(std::uint16_t CurrentId, const std::vector<std::uint16_t>& Map,
                std::uint16_t& OutSavedId, const char* Kind, std::string* OutError);

/// 文件下标 → 当前 ID；InvalidId 原样保留。
bool MapReadId(std::uint16_t SavedId, const std::vector<std::uint16_t>& Map,
               std::uint16_t& OutCurrentId, const char* Kind, std::string* OutError);

} // namespace World::Save
