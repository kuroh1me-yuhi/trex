#!/usr/bin/env python3
"""world - 从 Data/*.json 生成 constexpr 数据头（S1）。

输出：Source/FactorySim/Core/Generated/DataTables.h

用法：
    python Tools/gen_data_header.py            # 校验 + 生成
    python Tools/gen_data_header.py --check    # 只比对，不写文件；过期返回 1
    python Tools/gen_data_header.py --output <path>

生成前会跑一遍 validate_data 的全部检查；数据不合法时拒绝生成。
所有数组以 Data/*.json 的顺序分配 uint16 Id（科技按拓扑序），因此在数据里
调整条目顺序会改变 Id —— 存档兼容期只允许追加，见 Data/README.md。
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from validate_data import (  # noqa: E402  (script-dir import)
    DEFAULT_DATA_DIR,
    REPO_ROOT,
    DataError,
    ProjectData,
    load_project,
    topo_sort_techs,
    validate_project,
)

DEFAULT_OUTPUT = REPO_ROOT / "Source" / "FactorySim" / "Core" / "Generated" / "DataTables.h"

MAX_RECIPE_INPUTS = 4
MAX_RECIPE_OUTPUTS = 4
MAX_RECIPE_STATIONS = 3
MAX_TECH_PREREQUISITES = 4
MAX_TECH_UNLOCKS = 4
MAX_MACHINE_FUELS = 2

ITEM_CATEGORY_ENUM = {
    "ore": "Ore",
    "ingot": "Ingot",
    "material": "Material",
    "part": "Part",
    "component": "Component",
    "fuel": "Fuel",
    "fluid": "Fluid",
    "research": "Research",
    "building": "Building",
}

MACHINE_KIND_ENUM = {
    "miner": "Miner",
    "smelter": "Smelter",
    "assembler": "Assembler",
    "crusher": "Crusher",
    "foundry": "Foundry",
    "chemical": "Chemical",
    "belt": "Belt",
    "pipe": "Pipe",
    "inserter": "Inserter",
    "generator": "Generator",
    "power_pole": "PowerPole",
    "storage_tank": "StorageTank",
    "chest": "Chest",
    "lab": "Lab",
    "turret": "Turret",
    "wall": "Wall",
}

# 清单 8/9/10：建造栏分类 / 机械子类 / 尺寸筛选（UI 标签，与行为 kind 正交）。
MACHINE_CATEGORY_ENUM = {
    "building": "Building",
    "machine": "Machine",
    "decoration": "Decoration",
    "vehicle": "Vehicle",
}

MACHINE_GROUP_ENUM = {
    "shaping": "Shaping",
    "reaction": "Reaction",
    "synthesis": "Synthesis",
    "storage": "Storage",
    "power": "Power",
    "other": "Other",
}

MACHINE_SIZE_ENUM = {
    "small": "Small",
    "large": "Large",
    "mega": "Mega",
    "orbital": "Orbital",
}

RECIPE_CATEGORY_ENUM = {
    "smelting": "Smelting",
    "casting": "Casting",
    "crushing": "Crushing",
    "assembly": "Assembly",
    "chemistry": "Chemistry",
}

TECH_ROUTE_ENUM = {
    "power": "Power",
    "logistics": "Logistics",
    "materials": "Materials",
}


def cpp_string(value: str) -> str:
    """JSON 字符串转 C++ 字符串字面量；UTF-8 原样保留。"""
    return json.dumps(value, ensure_ascii=False)


def cpp_name(value: str) -> str:
    return "_".join(part.capitalize() for part in value.split("_"))


def assign_ids(entries: list[dict]) -> dict[str, int]:
    return {entry["id"]: index for index, entry in enumerate(entries)}


def check_capacity(project: ProjectData) -> list[str]:
    errors: list[str] = []
    for recipe in project.recipes:
        if len(recipe["inputs"]) > MAX_RECIPE_INPUTS:
            errors.append(f"recipe {recipe['id']}: > {MAX_RECIPE_INPUTS} inputs")
        if len(recipe["outputs"]) > MAX_RECIPE_OUTPUTS:
            errors.append(f"recipe {recipe['id']}: > {MAX_RECIPE_OUTPUTS} outputs")
        if len(recipe["stations"]) > MAX_RECIPE_STATIONS:
            errors.append(f"recipe {recipe['id']}: > {MAX_RECIPE_STATIONS} stations")
    for tech in project.techs:
        if len(tech["prerequisites"]) > MAX_TECH_PREREQUISITES:
            errors.append(f"tech {tech['id']}: > {MAX_TECH_PREREQUISITES} prerequisites")
        if len(tech["unlocks"]["recipes"]) > MAX_TECH_UNLOCKS:
            errors.append(f"tech {tech['id']}: > {MAX_TECH_UNLOCKS} unlocked recipes")
    for machine in project.machines:
        fuels = machine.get("generator", {}).get("fuelItems", [])
        if len(fuels) > MAX_MACHINE_FUELS:
            errors.append(f"machine {machine['id']}: > {MAX_MACHINE_FUELS} fuel items")
    return errors


def padded(values: list[int], size: int, padding: str = "InvalidId") -> str:
    entries = [str(value) for value in values] + [padding] * (size - len(values))
    return "{" + ", ".join(entries) + "}"


def emit_items(project: ProjectData, item_ids: dict[str, int]) -> list[str]:
    lines = [f"inline constexpr std::array<ItemDef, {len(project.items)}> Items{{{{"]
    for index, item in enumerate(project.items):
        parts = [
            f".Id = {index}",
            f".Key = {cpp_string(item['id'])}",
            f".Name = {cpp_string(item['name'])}",
            f".Category = ItemCategory::{ITEM_CATEGORY_ENUM[item['category']]}",
            f".StackSize = {item['stackSize']}",
        ]
        if "fuelValue" in item:
            parts.append(f".FuelValue = {item['fuelValue']}")
        if item.get("source"):
            parts.append(".bSource = true")
        lines.append(f"    ItemDef{{{', '.join(parts)}}},")
    lines.append("}};")
    return lines


def emit_machines(project: ProjectData, machine_ids: dict[str, int], item_ids: dict[str, int]) -> list[str]:
    lines = [f"inline constexpr std::array<MachineDef, {len(project.machines)}> Machines{{{{"]
    for index, machine in enumerate(project.machines):
        power = machine["power"]
        parts = [
            f".Id = {index}",
            f".Key = {cpp_string(machine['id'])}",
            f".Name = {cpp_string(machine['name'])}",
            f".Kind = MachineKind::{MACHINE_KIND_ENUM[machine['kind']]}",
            f".Category = MachineCategory::{MACHINE_CATEGORY_ENUM[machine['category']]}",
            f".Group = MachineGroup::{MACHINE_GROUP_ENUM[machine['group']]}",
            f".Size = MachineSize::{MACHINE_SIZE_ENUM[machine['size']]}",
            f".Width = {machine['footprint']['width']}",
            f".Height = {machine['footprint']['height']}",
            f".ConsumeKw = {power['consumeKw']}",
            f".ProduceKw = {power['produceKw']}",
        ]
        if "supplyRadius" in power:
            parts.append(f".SupplyRadius = {power['supplyRadius']}")
        if "maxHealth" in machine:
            parts.append(f".MaxHealth = {machine['maxHealth']}")
        build_item_key = machine.get("buildItem", machine["id"])
        if build_item_key not in item_ids:
            raise SystemExit(
                f"machine {machine['id']}: build item {build_item_key!r} is not in items.json"
            )
        parts.append(f".BuildItemId = {item_ids[build_item_key]}")
        belt = machine.get("belt")
        if belt:
            parts.append(f".BeltTier = {belt['tier']}")
            parts.append(f".BeltSpeedPerSecond = {belt['speedPerSecond']}")
        pipe = machine.get("pipe")
        if pipe:
            parts.append(f".PipeTier = {pipe['tier']}")
            parts.append(f".PipeFlowPerSecond = {pipe['flowPerSecond']}")
            if pipe.get("pump"):
                parts.append(".bPipePump = true")
        crafting = machine.get("crafting")
        if crafting:
            parts.append(f".InputSlots = {crafting['inputSlots']}")
            parts.append(f".OutputSlots = {crafting['outputSlots']}")
            parts.append(f".CraftSpeedPercent = {crafting['speedPercent']}")
        extraction = machine.get("extraction")
        if extraction:
            parts.append(f".MiningTicksPerItem = {extraction['ticksPerItem']}")
        inserter = machine.get("inserter")
        if inserter:
            parts.append(f".InserterTicksPerSwing = {inserter['ticksPerSwing']}")
            parts.append(f".InserterReach = {inserter['reach']}")
        generator = machine.get("generator")
        if generator:
            fuel_ids = [item_ids[fuel] for fuel in generator["fuelItems"]]
            parts.append(f".FuelItemCount = {len(fuel_ids)}")
            parts.append(f".FuelItems = {padded(fuel_ids, MAX_MACHINE_FUELS)}")
            parts.append(f".TicksPerFuelUnit = {generator['ticksPerFuelUnit']}")
        storage = machine.get("storage")
        if storage:
            parts.append(f".StorageSlots = {storage['slots']}")
        tank = machine.get("tank")
        if tank:
            parts.append(f".TankCapacity = {tank['capacity']}")
        research = machine.get("research")
        if research:
            parts.append(f".LabTicksPerCycle = {research['ticksPerCycle']}")
            parts.append(f".LabPacksPerCycle = {research['packsPerCycle']}")
            parts.append(f".LabPointsPerCycle = {research['pointsPerCycle']}")
        turret = machine.get("turret")
        if turret:
            parts.append(f".TurretRange = {turret['range']}")
            parts.append(f".TurretDamage = {turret['damage']}")
            parts.append(f".TurretFireTicks = {turret['fireTicks']}")
        lines.append(f"    MachineDef{{{', '.join(parts)}}},")
    lines.append("}};")
    return lines


def emit_recipes(project: ProjectData, item_ids: dict[str, int], machine_ids: dict[str, int], recipe_ids: dict[str, int]) -> list[str]:
    lines = [f"inline constexpr std::array<RecipeDef, {len(project.recipes)}> Recipes{{{{"]
    for index, recipe in enumerate(project.recipes):
        station_ids: list[str] = []
        for station in recipe["stations"]:
            station_ids.append("HandStationId" if station == "hand" else str(machine_ids[station]))
        input_ios = [f"RecipeIo{{{item_ids[entry['item']]}, {entry['count']}}}" for entry in recipe["inputs"]]
        output_ios = [f"RecipeIo{{{item_ids[entry['item']]}, {entry['count']}}}" for entry in recipe["outputs"]]
        parts = [
            f".Id = {index}",
            f".Key = {cpp_string(recipe['id'])}",
            f".Name = {cpp_string(recipe['name'])}",
            f".Category = RecipeCategory::{RECIPE_CATEGORY_ENUM[recipe['category']]}",
            f".TimeTicks = {recipe['timeTicks']}",
            f".StationCount = {len(station_ids)}",
            f".Stations = {padded(station_ids, MAX_RECIPE_STATIONS)}",
            f".InputCount = {len(input_ios)}",
            f".Inputs = {padded(input_ios, MAX_RECIPE_INPUTS, 'RecipeIo{}')}",
            f".OutputCount = {len(output_ios)}",
            f".Outputs = {padded(output_ios, MAX_RECIPE_OUTPUTS, 'RecipeIo{}')}",
        ]
        if "alternativeOf" in recipe:
            parts.append(f".AlternativeOf = {recipe_ids[recipe['alternativeOf']]}")
        lines.append(f"    RecipeDef{{{', '.join(parts)}}},")
    lines.append("}};")
    return lines


def emit_techs(project: ProjectData, recipe_ids: dict[str, int]) -> tuple[list[str], dict[str, int]]:
    ordered = topo_sort_techs(project.techs)
    tech_ids = assign_ids(ordered)
    lines = [f"inline constexpr std::array<TechDef, {len(ordered)}> Techs{{{{"]
    for index, tech in enumerate(ordered):
        prereq_ids = [tech_ids[prereq] for prereq in tech["prerequisites"]]
        unlock_ids = [recipe_ids[recipe] for recipe in tech["unlocks"]["recipes"]]
        parts = [
            f".Id = {index}",
            f".Key = {cpp_string(tech['id'])}",
            f".Name = {cpp_string(tech['name'])}",
            f".Route = TechRoute::{TECH_ROUTE_ENUM[tech['route']]}",
            f".Cost = {tech['cost']}",
            f".PrerequisiteCount = {len(prereq_ids)}",
            f".Prerequisites = {padded(prereq_ids, MAX_TECH_PREREQUISITES)}",
            f".UnlockCount = {len(unlock_ids)}",
            f".Unlocks = {padded(unlock_ids, MAX_TECH_UNLOCKS)}",
        ]
        lines.append(f"    TechDef{{{', '.join(parts)}}},")
    lines.append("}};")
    return lines, tech_ids


HEADER_STRUCTS = """\
inline constexpr std::uint32_t DataSchemaVersion = 1;

inline constexpr std::uint8_t MaxRecipeInputs = 4;
inline constexpr std::uint8_t MaxRecipeOutputs = 4;
inline constexpr std::uint8_t MaxRecipeStations = 3;
inline constexpr std::uint8_t MaxTechPrerequisites = 4;
inline constexpr std::uint8_t MaxTechUnlocks = 4;
inline constexpr std::uint8_t MaxMachineFuels = 2;

enum class ItemCategory : std::uint8_t
{
    Ore,
    Ingot,
    Material,
    Part,
    Component,
    Fuel,
    Fluid,
    Research,
    Building,
};

enum class MachineKind : std::uint8_t
{
    Miner,
    Smelter,
    Assembler,
    Crusher,
    Foundry,
    Chemical,
    Belt,
    Inserter,
    Generator,
    PowerPole,
    StorageTank,
    Chest,
    Lab,
    Turret,
    Wall,
    Pipe,
};

// 清单 8/9/10：建造栏 UI 分类标签（与 MachineKind 行为类别正交）。
enum class MachineCategory : std::uint8_t
{
    Building,
    Machine,
    Decoration,
    Vehicle,
};

enum class MachineGroup : std::uint8_t
{
    Shaping,
    Reaction,
    Synthesis,
    Storage,
    Power,
    Other,
};

enum class MachineSize : std::uint8_t
{
    Small,
    Large,
    Mega,
    Orbital,
};

enum class RecipeCategory : std::uint8_t
{
    Smelting,
    Casting,
    Crushing,
    Assembly,
    Chemistry,
};

enum class TechRoute : std::uint8_t
{
    Power,
    Logistics,
    Materials,
};

struct ItemDef
{
    std::uint16_t Id = InvalidId;
    std::string_view Key;
    std::string_view Name;
    ItemCategory Category = ItemCategory::Ore;
    std::uint16_t StackSize = 0;
    std::int32_t FuelValue = 0;
    bool bSource = false;
};

struct MachineDef
{
    std::uint16_t Id = InvalidId;
    std::string_view Key;
    std::string_view Name;
    MachineKind Kind = MachineKind::Wall;
    // 清单 8/9/10：UI 分类/子类/尺寸筛选（标签先于数据存在，装饰/载具当前无条目）。
    MachineCategory Category = MachineCategory::Machine;
    MachineGroup Group = MachineGroup::Other;
    MachineSize Size = MachineSize::Small;
    std::uint8_t Width = 1;
    std::uint8_t Height = 1;
    std::int32_t ConsumeKw = 0;
    std::int32_t ProduceKw = 0;
    std::int32_t SupplyRadius = 0;
    std::int32_t MaxHealth = 0;

    // S13.3: build item id (machines may reuse another machine's building item; default = same id)
    std::uint16_t BuildItemId = InvalidId;

    // belt (S3 legacy data; S13.3 keeps it only for old-save migration)
    std::uint8_t BeltTier = 0;
    std::int32_t BeltSpeedPerSecond = 0;

    // pipe (S13.3): tier 1..3, integer flow in items/second, optional pump
    std::uint8_t PipeTier = 0;
    std::int32_t PipeFlowPerSecond = 0;
    bool bPipePump = false;

    // crafting station
    std::uint8_t InputSlots = 0;
    std::uint8_t OutputSlots = 0;
    std::int16_t CraftSpeedPercent = 0;

    // miner
    std::int32_t MiningTicksPerItem = 0;

    // inserter
    std::uint8_t InserterTicksPerSwing = 0;
    std::uint8_t InserterReach = 0;

    // generator
    std::uint8_t FuelItemCount = 0;
    std::array<std::uint16_t, MaxMachineFuels> FuelItems{InvalidId, InvalidId};
    std::int32_t TicksPerFuelUnit = 0;

    // storage / tank
    std::int32_t StorageSlots = 0;
    std::int32_t TankCapacity = 0;

    // lab
    std::uint8_t LabTicksPerCycle = 0;
    std::uint8_t LabPacksPerCycle = 0;
    std::int32_t LabPointsPerCycle = 0;

    // turret
    std::int32_t TurretRange = 0;
    std::int32_t TurretDamage = 0;
    std::uint8_t TurretFireTicks = 0;
};

struct RecipeIo
{
    std::uint16_t ItemId = InvalidId;
    std::uint16_t Count = 0;
};

struct RecipeDef
{
    std::uint16_t Id = InvalidId;
    std::string_view Key;
    std::string_view Name;
    RecipeCategory Category = RecipeCategory::Assembly;
    std::uint16_t TimeTicks = 0;
    std::uint8_t StationCount = 0;
    std::array<std::uint16_t, MaxRecipeStations> Stations{InvalidId, InvalidId, InvalidId};
    std::uint8_t InputCount = 0;
    std::array<RecipeIo, MaxRecipeInputs> Inputs{};
    std::uint8_t OutputCount = 0;
    std::array<RecipeIo, MaxRecipeOutputs> Outputs{};
    std::uint16_t AlternativeOf = InvalidId;
};

struct TechDef
{
    std::uint16_t Id = InvalidId;
    std::string_view Key;
    std::string_view Name;
    TechRoute Route = TechRoute::Power;
    std::uint16_t Cost = 0;
    std::uint8_t PrerequisiteCount = 0;
    std::array<std::uint16_t, MaxTechPrerequisites> Prerequisites{
        InvalidId, InvalidId, InvalidId, InvalidId};
    std::uint8_t UnlockCount = 0;
    std::array<std::uint16_t, MaxTechUnlocks> Unlocks{
        InvalidId, InvalidId, InvalidId, InvalidId};
};
"""

HEADER_LOOKUPS = """\
[[nodiscard]] constexpr const ItemDef* FindItemDef(std::uint16_t Id) noexcept
{
    for (const ItemDef& Def : Items)
    {
        if (Def.Id == Id)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const ItemDef* FindItemDef(std::string_view Key) noexcept
{
    for (const ItemDef& Def : Items)
    {
        if (Def.Key == Key)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr std::uint16_t FindItemId(std::string_view Key) noexcept
{
    const ItemDef* Def = FindItemDef(Key);
    return Def != nullptr ? Def->Id : InvalidId;
}

[[nodiscard]] constexpr const MachineDef* FindMachineDef(std::uint16_t Id) noexcept
{
    for (const MachineDef& Def : Machines)
    {
        if (Def.Id == Id)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const MachineDef* FindMachineDef(std::string_view Key) noexcept
{
    for (const MachineDef& Def : Machines)
    {
        if (Def.Key == Key)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr std::uint16_t FindMachineId(std::string_view Key) noexcept
{
    const MachineDef* Def = FindMachineDef(Key);
    return Def != nullptr ? Def->Id : InvalidId;
}

[[nodiscard]] constexpr const RecipeDef* FindRecipeDef(std::uint16_t Id) noexcept
{
    for (const RecipeDef& Def : Recipes)
    {
        if (Def.Id == Id)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const RecipeDef* FindRecipeDef(std::string_view Key) noexcept
{
    for (const RecipeDef& Def : Recipes)
    {
        if (Def.Key == Key)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr std::uint16_t FindRecipeId(std::string_view Key) noexcept
{
    const RecipeDef* Def = FindRecipeDef(Key);
    return Def != nullptr ? Def->Id : InvalidId;
}

[[nodiscard]] constexpr const TechDef* FindTechDef(std::uint16_t Id) noexcept
{
    for (const TechDef& Def : Techs)
    {
        if (Def.Id == Id)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr const TechDef* FindTechDef(std::string_view Key) noexcept
{
    for (const TechDef& Def : Techs)
    {
        if (Def.Key == Key)
        {
            return &Def;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr std::uint16_t FindTechId(std::string_view Key) noexcept
{
    const TechDef* Def = FindTechDef(Key);
    return Def != nullptr ? Def->Id : InvalidId;
}

// 清单 8/9/10：UI 分类标签的显示名（UTF-8 原样保留）。
[[nodiscard]] constexpr std::string_view MachineCategoryName(MachineCategory Value) noexcept
{
    switch (Value)
    {
        case MachineCategory::Building: return "建筑";
        case MachineCategory::Machine: return "机械";
        case MachineCategory::Decoration: return "装饰";
        case MachineCategory::Vehicle: return "载具";
    }
    return "";
}

[[nodiscard]] constexpr std::string_view MachineGroupName(MachineGroup Value) noexcept
{
    switch (Value)
    {
        case MachineGroup::Shaping: return "形变机器";
        case MachineGroup::Reaction: return "反应机器";
        case MachineGroup::Synthesis: return "合成机器";
        case MachineGroup::Storage: return "存储机器";
        case MachineGroup::Power: return "发电机器和导线";
        case MachineGroup::Other: return "其它";
    }
    return "";
}

[[nodiscard]] constexpr std::string_view MachineSizeName(MachineSize Value) noexcept
{
    switch (Value)
    {
        case MachineSize::Small: return "小型机器";
        case MachineSize::Large: return "大型机器";
        case MachineSize::Mega: return "巨构";
        case MachineSize::Orbital: return "天体机械";
    }
    return "";
}

[[nodiscard]] constexpr bool IsHandStation(std::uint16_t StationId) noexcept
{
    return StationId == HandStationId;
}

// 生成器保证科技按拓扑序编号：前置的 Id 一定小于当前节点。
[[nodiscard]] constexpr bool TechPrerequisitesAreTopological() noexcept
{
    for (const TechDef& Def : Techs)
    {
        for (std::uint8_t Index = 0; Index < Def.PrerequisiteCount; ++Index)
        {
            if (Def.Prerequisites[Index] >= Def.Id)
            {
                return false;
            }
        }
    }
    return true;
}

static_assert(TechPrerequisitesAreTopological(), "tech table must be topologically ordered");
"""


def build_header(project: ProjectData) -> tuple[str, dict[str, int]]:
    item_ids = assign_ids(project.items)
    machine_ids = assign_ids(project.machines)
    recipe_ids = assign_ids(project.recipes)

    tech_lines, tech_ids = emit_techs(project, recipe_ids)
    starting_ids = [recipe_ids[recipe_id] for recipe_id in project.starting_recipes]

    lines: list[str] = [
        "// AUTO-GENERATED FILE - DO NOT EDIT.",
        "// Generated by Tools/gen_data_header.py from Data/{items,machines,recipes,tech}.json.",
        "// Regenerate: python Tools/gen_data_header.py",
        "// Verify:     python Tools/gen_data_header.py --check",
        "",
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <string_view>",
        "",
        "namespace World::Data",
        "{",
        "",
        "// 存储层用固定宽度 Id；0xFFFF 表示空槽，0xFFFE 表示手搓工位。",
        "inline constexpr std::uint16_t InvalidId = 0xFFFFu;",
        "inline constexpr std::uint16_t HandStationId = 0xFFFEu;",
        "",
        HEADER_STRUCTS.rstrip(),
        "",
    ]
    lines.extend(emit_items(project, item_ids))
    lines.append("")
    lines.extend(emit_machines(project, machine_ids, item_ids))
    lines.append("")
    lines.extend(emit_recipes(project, item_ids, machine_ids, recipe_ids))
    lines.append("")
    lines.extend(tech_lines)
    lines.append("")
    lines.append(
        f"inline constexpr std::array<std::uint16_t, {len(starting_ids)}> StartingRecipes{{{{"
        + ", ".join(str(recipe_id) for recipe_id in starting_ids)
        + "}};"
    )
    lines.append("")
    lines.append(HEADER_LOOKUPS.rstrip())
    lines.append("")
    lines.append(f"static_assert(Items.size() == {len(project.items)});")
    lines.append(f"static_assert(Machines.size() == {len(project.machines)});")
    lines.append(f"static_assert(Recipes.size() == {len(project.recipes)});")
    lines.append(f"static_assert(Techs.size() == {len(project.techs)});")
    lines.append(f"static_assert(StartingRecipes.size() == {len(starting_ids)});")
    lines.append("")
    lines.append("} // namespace World::Data")
    lines.append("")

    stats = {
        "items": len(project.items),
        "machines": len(project.machines),
        "recipes": len(project.recipes),
        "techs": len(project.techs),
        "startingRecipes": len(starting_ids),
    }
    return "\n".join(lines), stats


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="从 Data/*.json 生成 DataTables.h（仅标准库）")
    parser.add_argument("--data", default=str(DEFAULT_DATA_DIR), help="Data 目录，默认仓库内 Data/")
    parser.add_argument("--output", default=str(DEFAULT_OUTPUT), help="输出头文件路径")
    parser.add_argument("--check", action="store_true", help="只检查生成头是否与数据一致，不写文件")
    args = parser.parse_args(argv)

    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")
        sys.stderr.reconfigure(encoding="utf-8", errors="backslashreplace")
    except (AttributeError, ValueError):
        pass

    try:
        project = load_project(Path(args.data))
    except DataError as exc:
        for message in exc.errors:
            print(f"[FAIL] {message}")
        print("生成失败：数据无法加载。")
        return 1

    problems = validate_project(project)
    if problems.errors:
        print(f"[FAIL] 数据校验未通过（{len(problems.errors)} 条），拒绝生成头：")
        for message in problems.errors:
            print(f"  {message}")
        return 1

    capacity_errors = check_capacity(project)
    if capacity_errors:
        print("[FAIL] 数据超出生成头容量上限：")
        for message in capacity_errors:
            print(f"  {message}")
        return 1

    header, stats = build_header(project)
    output_path = Path(args.output)

    if args.check:
        if not output_path.is_file():
            print(f"[FAIL] 生成头不存在：{output_path}")
            return 1
        existing = output_path.read_text(encoding="utf-8")
        if existing != header:
            print(f"[FAIL] 生成头已过期：{output_path}")
            print("       运行 python Tools/gen_data_header.py 重新生成。")
            return 1
        print(
            f"[OK] 生成头与数据一致：{output_path} "
            f"({stats['items']} items, {stats['machines']} machines, "
            f"{stats['recipes']} recipes, {stats['techs']} techs)"
        )
        return 0

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(header, encoding="utf-8", newline="\n")
    print(
        f"[OK] 已生成 {output_path} "
        f"({stats['items']} items, {stats['machines']} machines, "
        f"{stats['recipes']} recipes, {stats['techs']} techs, "
        f"{stats['startingRecipes']} starting recipes)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
