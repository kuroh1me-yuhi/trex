// world - 存档数据字典稳定 ID 映射实现（S4）
#include "FactorySave/Core/SaveIdMap.h"

#include <string_view>

namespace World::Save
{

namespace
{

/// 改名前的物品 Key → 当前 Key。只用于兼容旧存档（Key 改名本身不改物品 Id）。
struct FLegacyItemKeyAlias
{
    std::string_view OldKey;
    std::string_view NewKey;
};

constexpr FLegacyItemKeyAlias LegacyItemKeyAliases[] = {
    {"iron_ore", "magnetite_ore"},   {"copper_ore", "chalcopyrite_ore"},
    {"crude_oil", "oilsands"},       {"rare_ore", "monazite_ore"},
    {"shale_gas", "limonite_ore"},   {"lithium_ore", "spodumene_ore"},
    {"uranium_ore", "pitchblende_ore"},
};

void SetIdMapError(std::string* OutError, std::string Message)
{
    if (OutError != nullptr)
    {
        *OutError = std::move(Message);
    }
}

bool ValidateKeys(const std::vector<std::string>& Keys, const char* Kind, std::string* OutError)
{
    if (Keys.empty())
    {
        SetIdMapError(OutError, std::string("save data dictionary has no ") + Kind + " keys");
        return false;
    }
    if (Keys.size() > MaxDataKeys)
    {
        SetIdMapError(OutError, std::string("save data dictionary has too many ") + Kind + " keys");
        return false;
    }
    for (std::size_t Index = 0; Index < Keys.size(); ++Index)
    {
        if (Keys[Index].empty() || Keys[Index].size() > MaxDataKeyBytes)
        {
            SetIdMapError(OutError, std::string("save data dictionary has an invalid ") + Kind +
                                   " key at index " + std::to_string(Index));
            return false;
        }
        for (std::size_t Other = 0; Other < Index; ++Other)
        {
            if (Keys[Other] == Keys[Index])
            {
                SetIdMapError(OutError, std::string("save data dictionary has duplicate ") + Kind +
                                       " key '" + Keys[Index] + "'");
                return false;
            }
        }
    }
    return true;
}

} // namespace

std::string_view LegacyItemKeyAlias(std::string_view Key)
{
    for (const FLegacyItemKeyAlias& Alias : LegacyItemKeyAliases)
    {
        if (Alias.OldKey == Key)
        {
            return Alias.NewKey;
        }
    }
    return {};
}

bool ValidateSaveDictionary(const SaveDataDictionary& Dictionary, std::string* OutError)
{
    return ValidateKeys(Dictionary.ItemKeys, "item", OutError) &&
           ValidateKeys(Dictionary.MachineKeys, "machine", OutError) &&
           ValidateKeys(Dictionary.RecipeKeys, "recipe", OutError) &&
           ValidateKeys(Dictionary.TechKeys, "tech", OutError);
}

bool BuildWriteIdMap(const SaveDataDictionary& Dictionary, SaveWriteIdMap& OutMap,
                     std::string* OutError)
{
    if (!ValidateSaveDictionary(Dictionary, OutError))
    {
        return false;
    }

    OutMap.Reset();

    auto FillMap = [OutError](const std::vector<std::string>& Keys,
                              std::vector<std::uint16_t>& Map, const char* Kind,
                              std::uint16_t (*FindId)(std::string_view),
                              bool bResolveLegacyItemKey) -> bool
    {
        for (std::size_t Index = 0; Index < Keys.size(); ++Index)
        {
            const std::string_view Legacy = bResolveLegacyItemKey
                                                ? LegacyItemKeyAlias(std::string_view(Keys[Index]))
                                                : std::string_view();
            const std::string_view ResolvedKey =
                Legacy.empty() ? std::string_view(Keys[Index]) : Legacy;
            const std::uint16_t CurrentId = FindId(ResolvedKey);
            if (CurrentId == Data::InvalidId)
            {
                SetIdMapError(OutError, std::string("save data dictionary ") + Kind + " key '" +
                                       Keys[Index] + "' is not present in the current data tables");
                return false;
            }
            if (Map[CurrentId] != Data::InvalidId)
            {
                SetIdMapError(OutError, std::string("save data dictionary maps two ") + Kind +
                                       " keys to current id " + std::to_string(CurrentId));
                return false;
            }
            Map[CurrentId] = static_cast<std::uint16_t>(Index);
        }
        return true;
    };

    if (!FillMap(Dictionary.ItemKeys, OutMap.ItemToSaved, "item", &Data::FindItemId, true) ||
        !FillMap(Dictionary.MachineKeys, OutMap.MachineToSaved, "machine", &Data::FindMachineId,
                 false) ||
        !FillMap(Dictionary.RecipeKeys, OutMap.RecipeToSaved, "recipe", &Data::FindRecipeId,
                 false) ||
        !FillMap(Dictionary.TechKeys, OutMap.TechToSaved, "tech", &Data::FindTechId, false))
    {
        return false;
    }
    return true;
}

bool BuildReadIdMap(const SaveDataDictionary& Dictionary, SaveReadIdMap& OutMap,
                    std::string* OutError)
{
    if (!ValidateSaveDictionary(Dictionary, OutError))
    {
        return false;
    }

    auto FillList = [OutError](const std::vector<std::string>& Keys,
                               std::vector<std::uint16_t>& OutIds, const char* Kind,
                               std::uint16_t (*FindId)(std::string_view),
                               bool bResolveLegacyItemKey) -> bool
    {
        OutIds.clear();
        OutIds.reserve(Keys.size());
        for (const std::string& Key : Keys)
        {
            const std::string_view Legacy =
                bResolveLegacyItemKey ? LegacyItemKeyAlias(std::string_view(Key))
                                      : std::string_view();
            const std::string_view ResolvedKey =
                Legacy.empty() ? std::string_view(Key) : Legacy;
            const std::uint16_t CurrentId = FindId(ResolvedKey);
            if (CurrentId == Data::InvalidId)
            {
                SetIdMapError(OutError, std::string("save references unknown ") + Kind + " key '" +
                                       Key + "'");
                return false;
            }
            OutIds.push_back(CurrentId);
        }
        return true;
    };

    return FillList(Dictionary.ItemKeys, OutMap.ItemFromSaved, "item", &Data::FindItemId, true) &&
           FillList(Dictionary.MachineKeys, OutMap.MachineFromSaved, "machine",
                    &Data::FindMachineId, false) &&
           FillList(Dictionary.RecipeKeys, OutMap.RecipeFromSaved, "recipe", &Data::FindRecipeId,
                    false) &&
           FillList(Dictionary.TechKeys, OutMap.TechFromSaved, "tech", &Data::FindTechId, false);
}

bool MapWriteId(std::uint16_t CurrentId, const std::vector<std::uint16_t>& Map,
                std::uint16_t& OutSavedId, const char* Kind, std::string* OutError)
{
    if (CurrentId == Data::InvalidId)
    {
        OutSavedId = Data::InvalidId;
        return true;
    }
    if (CurrentId >= Map.size() || Map[CurrentId] == Data::InvalidId)
    {
        SetIdMapError(OutError, std::string("unknown ") + Kind + " id " + std::to_string(CurrentId) +
                               " (not in save data dictionary)");
        return false;
    }
    OutSavedId = Map[CurrentId];
    return true;
}

bool MapReadId(std::uint16_t SavedId, const std::vector<std::uint16_t>& Map,
               std::uint16_t& OutCurrentId, const char* Kind, std::string* OutError)
{
    if (SavedId == Data::InvalidId)
    {
        OutCurrentId = Data::InvalidId;
        return true;
    }
    if (SavedId >= Map.size())
    {
        SetIdMapError(OutError, std::string("save has out-of-range ") + Kind + " dictionary index " +
                               std::to_string(SavedId));
        return false;
    }
    OutCurrentId = Map[SavedId];
    return true;
}

} // namespace World::Save
