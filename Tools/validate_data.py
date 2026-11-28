#!/usr/bin/env python3
"""world - 数据表校验器（S1，只依赖 Python 标准库）。

校验范围：
  1. 四张表符合 Data/schema/*.schema.json（本文件实现 draft-07 的受控子集，
     遇到 schema 里出现未实现的校验关键字会直接报错，绝不静默跳过）。
  2. ID 唯一、引用存在（物品 / 机器 / 配方 / 科技互相引用）。
  3. 配方物品依赖无环；科技 DAG 无环。
  4. 数值为正；机器字段与 kind 匹配；传送带 3 档齐全且速度递增
     （S11 起允许同档的流量控制占位，但必须复用标准档的 tier/speed）。
  5. 替代配方结构合法；科技对配方的解锁集合完整覆盖 recipes.json。

用法：
    python Tools/validate_data.py            # 详细报告
    python Tools/validate_data.py --check    # CI 模式：摘要，失败退出码 1
    python Tools/validate_data.py --json     # 机器可读摘要

退出码：0 = 通过；1 = 数据或 schema 有问题；2 = 命令行参数错误。
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_DATA_DIR = REPO_ROOT / "Data"

SCHEMA_SPECS = (
    ("items", "items.json", "schema/item.schema.json"),
    ("machines", "machines.json", "schema/machine.schema.json"),
    ("recipes", "recipes.json", "schema/recipe.schema.json"),
    ("techs", "tech.json", "schema/tech.schema.json"),
)

MIN_COUNTS = {"items": 20, "machines": 15, "recipes": 25, "techs": 30}
MIN_TECHS_PER_ROUTE = 8
EXPECTED_BELT_TIERS = 3
EXPECTED_PIPE_TIERS = 3
MIN_ALT_RECIPES = 3

ORE_TYPES = (
    "magnetite",
    "chalcopyrite",
    "coal",
    "stone",
    "oilsands",
    "monazite",
    "limonite",
    "natural_gas",
    "sulfur",
    "bauxite",
    "spodumene",
    "pitchblende",
)

MACHINE_KINDS = (
    "miner",
    "smelter",
    "assembler",
    "crusher",
    "foundry",
    "chemical",
    "belt",
    "pipe",
    "inserter",
    "generator",
    "power_pole",
    "storage_tank",
    "chest",
    "lab",
    "turret",
    "wall",
)

# 配方类别 -> 允许的工位机器 kind（hand 单独处理，只允许用于 assembly）。
CATEGORY_STATION_KINDS = {
    "smelting": {"smelter"},
    "casting": {"foundry"},
    "crushing": {"crusher"},
    "chemistry": {"chemical"},
    "assembly": {"assembler"},
}

# 机器可选功能块 -> 唯一允许使用它的 kind。
FEATURE_KIND = {
    "crafting": {"smelter", "assembler", "crusher", "foundry", "chemical"},
    "belt": {"belt"},
    "pipe": {"pipe"},
    "extraction": {"miner"},
    "inserter": {"inserter"},
    "generator": {"generator"},
    "storage": {"chest"},
    "tank": {"storage_tank"},
    "research": {"lab"},
    "turret": {"turret"},
}


class DataError(Exception):
    """加载阶段（文件缺失 / JSON 语法 / schema）失败。"""

    def __init__(self, errors: Iterable[str]):
        self.errors = list(errors)
        super().__init__("\n".join(self.errors))


class SchemaError(Exception):
    """schema 本身用了未实现的 draft-07 关键字或 $ref 无法解析。"""


@dataclass
class Problems:
    errors: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)

    def error(self, code: str, message: str) -> None:
        self.errors.append(f"[{code}] {message}")

    def warn(self, code: str, message: str) -> None:
        self.warnings.append(f"[{code}] {message}")


@dataclass
class ProjectData:
    data_dir: Path
    items: list[dict[str, Any]]
    machines: list[dict[str, Any]]
    recipes: list[dict[str, Any]]
    techs: list[dict[str, Any]]
    starting_recipes: list[str]


# ---------------------------------------------------------------------------
# JSON Schema draft-07 受控子集
# ---------------------------------------------------------------------------

_METADATA_KEYWORDS = {
    "$schema",
    "$id",
    "title",
    "description",
    "definitions",
    "default",
    "examples",
}
_SUPPORTED_KEYWORDS = {
    "$ref",
    "type",
    "required",
    "properties",
    "additionalProperties",
    "items",
    "enum",
    "const",
    "minimum",
    "maximum",
    "exclusiveMinimum",
    "exclusiveMaximum",
    "minItems",
    "maxItems",
    "minLength",
    "maxLength",
    "pattern",
    "uniqueItems",
}


def _json_type_ok(value: Any, expected: str) -> bool:
    if expected == "object":
        return isinstance(value, dict)
    if expected == "array":
        return isinstance(value, list)
    if expected == "string":
        return isinstance(value, str)
    if expected == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if expected == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if expected == "boolean":
        return isinstance(value, bool)
    if expected == "null":
        return value is None
    raise SchemaError(f"unsupported JSON type: {expected}")


def _canonical(value: Any) -> str:
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))


class SchemaValidator:
    """只实现 Data/schema 里实际用到的 draft-07 子集；未知关键字一律报错。"""

    def __init__(self, schema: dict[str, Any], name: str):
        self.root = schema
        self.name = name
        self.errors: list[str] = []

    def validate(self, instance: Any) -> list[str]:
        self.errors = []
        self._validate(instance, self.root, "$")
        return list(self.errors)

    # -- internals ---------------------------------------------------------

    def _fail(self, path: str, message: str) -> None:
        if len(self.errors) < 200:
            self.errors.append(f"[schema:{self.name}] {path}: {message}")

    def _resolve(self, ref: str) -> dict[str, Any]:
        if not ref.startswith("#/"):
            raise SchemaError(f"unsupported $ref (only local pointers): {ref}")
        node: Any = self.root
        for raw in ref[2:].split("/"):
            part = raw.replace("~1", "/").replace("~0", "~")
            if not isinstance(node, dict) or part not in node:
                raise SchemaError(f"cannot resolve $ref: {ref}")
            node = node[part]
        if not isinstance(node, dict):
            raise SchemaError(f"$ref target is not a schema object: {ref}")
        return node

    def _validate(self, value: Any, schema: dict[str, Any], path: str) -> None:
        if not isinstance(schema, dict):
            raise SchemaError(f"schema node at {path} is not an object")

        if "$ref" in schema:
            target = self._resolve(schema["$ref"])
            self._validate(value, target, path)
            return

        unknown = set(schema) - _METADATA_KEYWORDS - _SUPPORTED_KEYWORDS
        if unknown:
            raise SchemaError(
                f"schema {self.name} at {path} uses unsupported keyword(s): {sorted(unknown)}"
            )

        expected_type = schema.get("type")
        if expected_type is not None and not _json_type_ok(value, expected_type):
            self._fail(path, f"expected {expected_type}, got {type(value).__name__}")
            return

        if "const" in schema and value != schema["const"]:
            self._fail(path, f"expected constant {schema['const']!r}, got {value!r}")
        if "enum" in schema and value not in schema["enum"]:
            self._fail(path, f"value {value!r} not in {schema['enum']!r}")

        if isinstance(value, (int, float)) and not isinstance(value, bool):
            if "minimum" in schema and value < schema["minimum"]:
                self._fail(path, f"{value} < minimum {schema['minimum']}")
            if "maximum" in schema and value > schema["maximum"]:
                self._fail(path, f"{value} > maximum {schema['maximum']}")
            if "exclusiveMinimum" in schema and value <= schema["exclusiveMinimum"]:
                self._fail(path, f"{value} <= exclusiveMinimum {schema['exclusiveMinimum']}")
            if "exclusiveMaximum" in schema and value >= schema["exclusiveMaximum"]:
                self._fail(path, f"{value} >= exclusiveMaximum {schema['exclusiveMaximum']}")

        if isinstance(value, str):
            if "minLength" in schema and len(value) < schema["minLength"]:
                self._fail(path, f"string shorter than minLength {schema['minLength']}")
            if "maxLength" in schema and len(value) > schema["maxLength"]:
                self._fail(path, f"string longer than maxLength {schema['maxLength']}")
            if "pattern" in schema and re.search(schema["pattern"], value) is None:
                self._fail(path, f"string {value!r} does not match {schema['pattern']!r}")

        if isinstance(value, list):
            if "minItems" in schema and len(value) < schema["minItems"]:
                self._fail(path, f"only {len(value)} item(s), minItems={schema['minItems']}")
            if "maxItems" in schema and len(value) > schema["maxItems"]:
                self._fail(path, f"{len(value)} item(s), maxItems={schema['maxItems']}")
            if schema.get("uniqueItems"):
                seen: set[str] = set()
                for index, entry in enumerate(value):
                    key = _canonical(entry)
                    if key in seen:
                        self._fail(f"{path}[{index}]", f"duplicate array entry {entry!r}")
                    seen.add(key)
            item_schema = schema.get("items")
            if isinstance(item_schema, dict):
                for index, entry in enumerate(value):
                    self._validate(entry, item_schema, f"{path}[{index}]")

        if isinstance(value, dict):
            required = schema.get("required", [])
            for key in required:
                if key not in value:
                    self._fail(path, f"missing required property {key!r}")
            properties = schema.get("properties", {})
            if not isinstance(properties, dict):
                raise SchemaError(f"properties at {path} is not an object")
            for key, entry in value.items():
                if key in properties:
                    self._validate(entry, properties[key], f"{path}.{key}")
                else:
                    additional = schema.get("additionalProperties", True)
                    if additional is False:
                        self._fail(path, f"unexpected property {key!r}")
                    elif isinstance(additional, dict):
                        self._validate(entry, additional, f"{path}.{key}")


# ---------------------------------------------------------------------------
# 加载
# ---------------------------------------------------------------------------

def _read_json(path: Path) -> Any:
    try:
        text = path.read_text(encoding="utf-8-sig")
    except OSError as exc:
        raise DataError([f"[load] cannot read {path}: {exc}"]) from exc
    try:
        return json.loads(text)
    except json.JSONDecodeError as exc:
        raise DataError([f"[load] {path}:{exc.lineno}:{exc.colno}: invalid JSON: {exc.msg}"]) from exc


def load_project(data_dir: Path | str = DEFAULT_DATA_DIR) -> ProjectData:
    data_dir = Path(data_dir)
    problems = Problems()
    instances: dict[str, Any] = {}

    for key, data_name, schema_name in SCHEMA_SPECS:
        data_path = data_dir / data_name
        schema_path = data_dir / schema_name
        if not data_path.is_file():
            problems.error("load", f"missing data file: {data_path}")
            continue
        if not schema_path.is_file():
            problems.error("load", f"missing schema file: {schema_path}")
            continue
        try:
            instance = _read_json(data_path)
            schema = _read_json(schema_path)
        except DataError as exc:
            problems.errors.extend(exc.errors)
            continue
        if not isinstance(schema, dict):
            problems.error("schema", f"{schema_path}: root must be an object")
            continue
        validator = SchemaValidator(schema, key)
        try:
            errors = validator.validate(instance)
        except SchemaError as exc:
            problems.error("schema", f"{schema_path}: {exc}")
            continue
        for message in errors:
            problems.error("schema", f"{data_path.name}: {message}")
        instances[key] = instance

    if problems.errors:
        raise DataError(problems.errors)

    tech_root = instances["techs"]
    return ProjectData(
        data_dir=data_dir,
        items=instances["items"]["items"],
        machines=instances["machines"]["machines"],
        recipes=instances["recipes"]["recipes"],
        techs=tech_root["techs"],
        starting_recipes=list(tech_root["startingUnlocks"]["recipes"]),
    )


# ---------------------------------------------------------------------------
# 图工具
# ---------------------------------------------------------------------------

def find_cycle(graph: dict[str, list[str]]) -> list[str] | None:
    """返回一个环（首尾相同）；无环返回 None。"""
    state: dict[str, int] = {}
    stack: list[str] = []

    def dfs(node: str) -> list[str] | None:
        state[node] = 1
        stack.append(node)
        for nxt in graph.get(node, ()):
            if state.get(nxt, 0) == 0:
                found = dfs(nxt)
                if found is not None:
                    return found
            elif state.get(nxt) == 1:
                start = stack.index(nxt)
                return stack[start:] + [nxt]
        stack.pop()
        state[node] = 2
        return None

    for node in graph:
        if state.get(node, 0) == 0:
            found = dfs(node)
            if found is not None:
                return found
    return None


def topo_sort_techs(techs: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """按前置关系拓扑排序；同层保持 JSON 原顺序。有环时抛 ValueError。"""
    by_id = {tech["id"]: tech for tech in techs}
    indegree = {tech_id: 0 for tech_id in by_id}
    children: dict[str, list[str]] = {tech_id: [] for tech_id in by_id}

    for tech in techs:
        tech_id = tech["id"]
        for prereq in tech["prerequisites"]:
            if prereq not in by_id:
                continue
            indegree[tech_id] += 1
            children[prereq].append(tech_id)

    ready = [tech["id"] for tech in techs if indegree[tech["id"]] == 0]
    ordered: list[dict[str, Any]] = []
    while ready:
        tech_id = ready.pop(0)
        ordered.append(by_id[tech_id])
        for child in children[tech_id]:
            indegree[child] -= 1
            if indegree[child] == 0:
                ready.append(child)

    if len(ordered) != len(techs):
        raise ValueError("technology graph contains a cycle")
    return ordered


def tech_depths(techs: list[dict[str, Any]]) -> dict[str, int]:
    """节点深度（无前置 = 1），用于报告与检查。"""
    by_id = {tech["id"]: tech for tech in techs}
    depth: dict[str, int] = {}
    for tech in topo_sort_techs(techs):
        parents = [depth[p] for p in tech["prerequisites"] if p in by_id]
        depth[tech["id"]] = 1 + (max(parents) if parents else 0)
    return depth


# ---------------------------------------------------------------------------
# 语义校验
# ---------------------------------------------------------------------------

def _duplicates(entries: list[dict[str, Any]]) -> list[str]:
    seen: set[str] = set()
    duplicates: list[str] = []
    for entry in entries:
        entry_id = entry["id"]
        if entry_id in seen and entry_id not in duplicates:
            duplicates.append(entry_id)
        seen.add(entry_id)
    return duplicates


def _check_recipe_io(
    recipe: dict[str, Any],
    item_ids: set[str],
    problems: Problems,
) -> None:
    recipe_id = recipe["id"]
    inputs = recipe["inputs"]
    outputs = recipe["outputs"]

    input_items = [entry["item"] for entry in inputs]
    output_items = [entry["item"] for entry in outputs]
    if len(input_items) != len(set(input_items)):
        problems.error("recipe.duplicate_input", f"recipe {recipe_id}: duplicate input item")
    if len(output_items) != len(set(output_items)):
        problems.error("recipe.duplicate_output", f"recipe {recipe_id}: duplicate output item")

    for entry in inputs:
        if entry["item"] not in item_ids:
            problems.error(
                "recipe.missing_item", f"recipe {recipe_id}: unknown input item {entry['item']!r}"
            )
    for entry in outputs:
        if entry["item"] not in item_ids:
            problems.error(
                "recipe.missing_item", f"recipe {recipe_id}: unknown output item {entry['item']!r}"
            )


def _check_machines(
    project: ProjectData,
    item_by_id: dict[str, dict[str, Any]],
    recipe_by_id: dict[str, dict[str, Any]],
    problems: Problems,
) -> None:
    machines = project.machines
    machine_by_id = {machine["id"]: machine for machine in machines}
    ore_type_to_item = {
        item["oreType"]: item["id"]
        for item in project.items
        if item.get("category") == "ore" and "oreType" in item
    }

    for machine in machines:
        machine_id = machine["id"]
        kind = machine["kind"]

        # S13.3：机器可以声明 buildItem（S1 稳定 Key）复用已有建筑物品；默认仍是同名物品。
        # 管道 3 档 + 泵复用 管道 I/II/III（物品 Key 保留 belt_t1..3 以兼容旧存档）。
        build_item_id = machine.get("buildItem", machine_id)
        build_item = item_by_id.get(build_item_id)
        if build_item is None:
            problems.error(
                "machine.missing_item",
                f"machine {machine_id}: build item {build_item_id!r} has no item definition",
            )
        elif build_item.get("category") != "building":
            problems.error(
                "machine.item_category",
                f"machine {machine_id}: build item {build_item_id!r} must be category 'building'",
            )

        for feature, kinds in FEATURE_KIND.items():
            present = feature in machine
            if present and kind not in kinds:
                problems.error(
                    "machine.feature_kind",
                    f"machine {machine_id} (kind={kind}) must not define '{feature}'",
                )
            if kind in kinds and not present:
                problems.error(
                    "machine.missing_feature",
                    f"machine {machine_id} (kind={kind}) is missing '{feature}'",
                )

        supply_radius = machine["power"].get("supplyRadius")
        if kind == "power_pole":
            if not isinstance(supply_radius, int) or supply_radius <= 0:
                problems.error(
                    "machine.pole_radius", f"power_pole {machine_id}: power.supplyRadius must be > 0"
                )
        elif supply_radius is not None:
            problems.error(
                "machine.pole_radius",
                f"machine {machine_id}: supplyRadius only belongs to power_pole",
            )

        if kind == "generator":
            if machine["power"]["produceKw"] <= 0 or machine["power"]["consumeKw"] != 0:
                problems.error(
                    "machine.generator_power",
                    f"generator {machine_id}: must produce power and consume none",
                )
            for fuel_id in machine["generator"]["fuelItems"]:
                fuel = item_by_id.get(fuel_id)
                if fuel is None:
                    problems.error(
                        "machine.missing_fuel", f"generator {machine_id}: unknown fuel {fuel_id!r}"
                    )
                elif fuel.get("fuelValue", 0) <= 0:
                    problems.error(
                        "machine.fuel_value",
                        f"generator {machine_id}: fuel item {fuel_id!r} has no positive fuelValue",
                    )
        elif machine["power"]["produceKw"] != 0:
            problems.error(
                "machine.power_produce",
                f"machine {machine_id}: only generators may set produceKw > 0",
            )

        if kind == "storage_tank":
            for fluid_id in machine["tank"]["fluidItems"]:
                fluid = item_by_id.get(fluid_id)
                if fluid is None:
                    problems.error(
                        "machine.missing_fluid",
                        f"storage_tank {machine_id}: unknown fluid item {fluid_id!r}",
                    )
                elif fluid.get("category") != "fluid":
                    problems.error(
                        "machine.fluid_category",
                        f"storage_tank {machine_id}: item {fluid_id!r} is not category 'fluid'",
                    )

        if kind == "lab":
            for pack_id in machine["research"]["packItems"]:
                pack = item_by_id.get(pack_id)
                if pack is None:
                    problems.error(
                        "machine.missing_pack",
                        f"lab {machine_id}: unknown research item {pack_id!r}",
                    )
                elif pack.get("category") != "research":
                    problems.error(
                        "machine.pack_category",
                        f"lab {machine_id}: item {pack_id!r} is not category 'research'",
                    )

        if kind == "miner":
            for ore_type in machine["extraction"]["oreTypes"]:
                if ore_type not in ORE_TYPES:
                    problems.error(
                        "machine.ore_type",
                        f"miner {machine_id}: unknown ore type {ore_type!r}",
                    )
                elif ore_type not in ore_type_to_item:
                    problems.error(
                        "machine.ore_type_item",
                        f"miner {machine_id}: ore type {ore_type!r} has no ore item",
                    )

    # 15 种 kind 必须全部出现（传送带算一种，三档见 belt 检查）。
    present_kinds = {machine["kind"] for machine in machines}
    missing_kinds = set(MACHINE_KINDS) - present_kinds
    extra_kinds = present_kinds - set(MACHINE_KINDS)
    if missing_kinds:
        problems.error("machine.kinds", f"missing machine kind(s): {sorted(missing_kinds)}")
    if extra_kinds:
        problems.error("machine.kinds", f"unknown machine kind(s): {sorted(extra_kinds)}")

    # 每台机器必须有建造配方（输出它的建造物品；S13.3 起可经 buildItem 复用）。
    produced = {entry["item"] for recipe in project.recipes for entry in recipe["outputs"]}
    for machine in machines:
        build_item_id = machine.get("buildItem", machine["id"])
        if build_item_id not in produced:
            problems.error(
                "machine.no_build_recipe",
                f"machine {machine['id']}: no recipe outputs its build item {build_item_id!r}",
            )

    # 传送带分档：三档齐全、tier 与编号一致、速度严格递增。
    # S11 起允许「同档的流量控制件」（分流器/合流器）以 kind=belt 登记为
    # 「传送带直通」占位：它们不是新档位，必须原样复用某个标准档的 (tier, speed)。
    belts = [machine for machine in machines if machine["kind"] == "belt"]
    belt_by_id = {machine["id"]: machine for machine in belts}
    standard_ids = [f"belt_t{tier}" for tier in range(1, EXPECTED_BELT_TIERS + 1)]
    missing = [belt_id for belt_id in standard_ids if belt_id not in belt_by_id]
    if missing:
        problems.error(
            "belt.count",
            f"missing standard belt definition(s) {missing}; expected belt_t1..belt_t{EXPECTED_BELT_TIERS}",
        )
    else:
        ordered = [belt_by_id[belt_id] for belt_id in standard_ids]
        for tier, machine in enumerate(ordered, start=1):
            if machine["belt"]["tier"] != tier:
                problems.error(
                    "belt.tiers",
                    f"{machine['id']}: tier must be {tier}, got {machine['belt']['tier']}",
                )
        for earlier, later in zip(ordered, ordered[1:]):
            if earlier["belt"]["speedPerSecond"] >= later["belt"]["speedPerSecond"]:
                problems.error(
                    "belt.speed",
                    f"belt speed must strictly increase: {earlier['id']}="
                    f"{earlier['belt']['speedPerSecond']} vs {later['id']}="
                    f"{later['belt']['speedPerSecond']}",
                )
        standard_pairs = {
            (machine["belt"]["tier"], machine["belt"]["speedPerSecond"]) for machine in ordered
        }
        for machine in belts:
            if machine["id"] in standard_ids:
                continue
            pair = (machine["belt"]["tier"], machine["belt"]["speedPerSecond"])
            if pair not in standard_pairs:
                problems.error(
                    "belt.alias",
                    f"{machine['id']}: flow-control belt placeholder must reuse a standard "
                    f"(tier, speed) pair {sorted(standard_pairs)}, got {pair}",
                )
        for machine in belts:
            build = recipe_by_id.get(machine["id"])
            if build is None:
                problems.error(
                    "belt.no_recipe", f"belt {machine['id']}: recipe id must match machine id"
                )

    # S13.3 管道分档：pipe_t1..3 必须齐全，tier 与编号一致，流量严格递增（10/20/40）；
    # 泵是管道网络的「压力源」，必须复用某个标准档的 (tier, flow) 对。
    pipes = [machine for machine in machines if machine["kind"] == "pipe"]
    pipe_by_id = {machine["id"]: machine for machine in pipes}
    pipe_ids = [f"pipe_t{tier}" for tier in range(1, EXPECTED_PIPE_TIERS + 1)]
    missing_pipes = [pipe_id for pipe_id in pipe_ids if pipe_id not in pipe_by_id]
    if missing_pipes:
        problems.error(
            "pipe.count",
            f"missing standard pipe definition(s) {missing_pipes}; expected pipe_t1..t{EXPECTED_PIPE_TIERS}",
        )
    else:
        ordered_pipes = [pipe_by_id[pipe_id] for pipe_id in pipe_ids]
        for tier, machine in enumerate(ordered_pipes, start=1):
            if machine["pipe"]["tier"] != tier:
                problems.error(
                    "pipe.tiers",
                    f"{machine['id']}: tier must be {tier}, got {machine['pipe']['tier']}",
                )
            if machine["pipe"].get("pump"):
                problems.error("pipe.pump_tier", f"{machine['id']}: standard pipe must not be a pump")
        for earlier, later in zip(ordered_pipes, ordered_pipes[1:]):
            if earlier["pipe"]["flowPerSecond"] >= later["pipe"]["flowPerSecond"]:
                problems.error(
                    "pipe.flow",
                    f"pipe flow must strictly increase: {earlier['id']}="
                    f"{earlier['pipe']['flowPerSecond']} vs {later['id']}="
                    f"{later['pipe']['flowPerSecond']}",
                )
        standard_pipe_pairs = {
            (machine["pipe"]["tier"], machine["pipe"]["flowPerSecond"])
            for machine in ordered_pipes
        }
        pump_count = 0
        for machine in pipes:
            if machine["id"] in pipe_ids:
                continue
            if not machine["pipe"].get("pump"):
                problems.error(
                    "pipe.alias",
                    f"{machine['id']}: extra pipe definition must be a pump (pump=true)",
                )
                continue
            pump_count += 1
            pair = (machine["pipe"]["tier"], machine["pipe"]["flowPerSecond"])
            if pair not in standard_pipe_pairs:
                problems.error(
                    "pipe.alias",
                    f"{machine['id']}: pump must reuse a standard (tier, flow) pair "
                    f"{sorted(standard_pipe_pairs)}, got {pair}",
                )
        if pump_count < 1:
            problems.error("pipe.pump", "expected at least one pump (pipe_pump) definition")


def _check_items(
    project: ProjectData,
    problems: Problems,
) -> dict[str, dict[str, Any]]:
    item_by_id: dict[str, dict[str, Any]] = {}
    for item in project.items:
        item_by_id.setdefault(item["id"], item)
    machine_build_items = {
        machine.get("buildItem", machine["id"]) for machine in project.machines
    }
    building_items = {item["id"] for item in project.items if item.get("category") == "building"}

    for machine in project.machines:
        build_item_id = machine.get("buildItem", machine["id"])
        if build_item_id not in building_items:
            problems.error(
                "item.machine_mismatch",
                f"machine {machine['id']}: build item {build_item_id!r} is missing or not category 'building'",
            )
    for item_id in building_items - machine_build_items:
        problems.error(
            "item.machine_mismatch",
            f"building item {item_id}: no machine definition uses it as build item",
        )

    ores = [item for item in project.items if item.get("category") == "ore"]
    ore_types = []
    for item in ores:
        ore_type = item.get("oreType")
        if ore_type is None:
            problems.error("item.ore_type", f"ore item {item['id']}: missing oreType")
        else:
            ore_types.append(ore_type)
    if sorted(ore_types) != sorted(ORE_TYPES):
        problems.error(
            "item.ore_types",
            f"expected exactly the ore types {list(ORE_TYPES)}, got {sorted(ore_types)}",
        )
    for item in project.items:
        if item.get("oreType") is not None and item.get("category") != "ore":
            problems.error(
                "item.ore_type_category",
                f"item {item['id']}: oreType only allowed when category='ore'",
            )
        if item.get("category") == "fuel" and "fuelValue" not in item:
            problems.error(
                "item.fuel_value", f"fuel item {item['id']}: missing fuelValue"
            )

    # 没有任何配方引用的物品：只警告（原油是 P2 预留资源）。
    referenced = {
        entry["item"]
        for recipe in project.recipes
        for key in ("inputs", "outputs")
        for entry in recipe[key]
    }
    for item in project.items:
        if item["id"] not in referenced:
            problems.warn(
                "item.unused",
                f"item {item['id']} is not used by any recipe (reserved for later phases?)",
            )

    # 矿脉生成能否产出这种矿：矿工 oreTypes 覆盖检查。
    extractable = {
        ore_type
        for machine in project.machines
        if machine["kind"] == "miner"
        for ore_type in machine["extraction"]["oreTypes"]
    }
    for item in ores:
        ore_type = item.get("oreType")
        if ore_type is not None and ore_type not in extractable:
            problems.warn(
                "item.not_extractable",
                f"ore item {item['id']} (type={ore_type}) is not in any miner's oreTypes",
            )

    return item_by_id


def _check_recipes(
    project: ProjectData,
    item_ids: set[str],
    machine_by_id: dict[str, dict[str, Any]],
    problems: Problems,
) -> dict[str, dict[str, Any]]:
    recipe_by_id: dict[str, dict[str, Any]] = {}
    for recipe in project.recipes:
        recipe_by_id.setdefault(recipe["id"], recipe)

    for recipe in project.recipes:
        recipe_id = recipe["id"]
        category = recipe["category"]
        _check_recipe_io(recipe, item_ids, problems)

        for station in recipe["stations"]:
            if station == "hand":
                if category != "assembly":
                    problems.error(
                        "recipe.hand_station",
                        f"recipe {recipe_id}: 'hand' is only allowed for assembly recipes",
                    )
                continue
            machine = machine_by_id.get(station)
            if machine is None:
                problems.error(
                    "recipe.missing_station",
                    f"recipe {recipe_id}: unknown station machine {station!r}",
                )
                continue
            allowed_kinds = CATEGORY_STATION_KINDS[category]
            if machine["kind"] not in allowed_kinds:
                problems.error(
                    "recipe.station_kind",
                    f"recipe {recipe_id}: station {station!r} (kind={machine['kind']}) "
                    f"cannot run {category} recipes",
                )

    # 替代配方结构。
    alt_count = 0
    for recipe in project.recipes:
        alt_of = recipe.get("alternativeOf")
        if alt_of is None:
            continue
        alt_count += 1
        base = recipe_by_id.get(alt_of)
        if base is None:
            problems.error(
                "recipe.alt_missing", f"recipe {recipe['id']}: alternativeOf {alt_of!r} not found"
            )
            continue
        if base.get("alternativeOf") is not None:
            problems.error(
                "recipe.alt_chain",
                f"recipe {recipe['id']}: alternativeOf must point to a base recipe, not an alternative",
            )
        if base["category"] != recipe["category"]:
            problems.error(
                "recipe.alt_category",
                f"recipe {recipe['id']}: alternative category differs from base {alt_of!r}",
            )
        base_outputs = {(entry["item"], entry["count"]) for entry in base["outputs"]}
        alt_outputs = {(entry["item"], entry["count"]) for entry in recipe["outputs"]}
        if {item for item, _ in base_outputs} != {item for item, _ in alt_outputs}:
            problems.error(
                "recipe.alt_outputs",
                f"recipe {recipe['id']}: alternative must output the same item set as {alt_of!r}",
            )
        base_inputs = {(entry["item"], entry["count"]) for entry in base["inputs"]}
        alt_inputs = {(entry["item"], entry["count"]) for entry in recipe["inputs"]}
        if base_inputs == alt_inputs:
            problems.error(
                "recipe.alt_inputs",
                f"recipe {recipe['id']}: alternative inputs are identical to {alt_of!r}",
            )

    if alt_count < MIN_ALT_RECIPES:
        problems.error(
            "recipe.alt_count",
            f"expected at least {MIN_ALT_RECIPES} alternative recipes, got {alt_count}",
        )

    # 物品依赖图：input item -> output item，边存在环 = 配方死锁。
    graph: dict[str, list[str]] = {item_id: [] for item_id in item_ids}
    for recipe in project.recipes:
        outputs = [entry["item"] for entry in recipe["outputs"]]
        for entry in recipe["inputs"]:
            source = entry["item"]
            if source not in graph:
                # 引用不存在的物品已在上面的 IO 检查里报错；这里跳过以免二次崩溃。
                continue
            for output in outputs:
                if output not in graph[source]:
                    graph[source].append(output)
    cycle = find_cycle(graph)
    if cycle is not None:
        problems.error("recipe.cycle", "recipe item dependency cycle: " + " -> ".join(cycle))

    return recipe_by_id


def _check_techs(
    project: ProjectData,
    recipe_ids: set[str],
    problems: Problems,
) -> dict[str, dict[str, Any]]:
    tech_by_id: dict[str, dict[str, Any]] = {}
    for tech in project.techs:
        tech_by_id.setdefault(tech["id"], tech)

    for tech in project.techs:
        tech_id = tech["id"]
        for prereq in tech["prerequisites"]:
            if prereq not in tech_by_id:
                problems.error(
                    "tech.missing_prereq", f"tech {tech_id}: unknown prerequisite {prereq!r}"
                )
            if prereq == tech_id:
                problems.error("tech.self_prereq", f"tech {tech_id}: depends on itself")
        unlocks = tech["unlocks"]["recipes"]
        if not unlocks:
            problems.error("tech.no_unlock", f"tech {tech_id}: unlocks no recipe")
        for recipe_id in unlocks:
            if recipe_id not in recipe_ids:
                problems.error(
                    "tech.missing_recipe", f"tech {tech_id}: unknown recipe {recipe_id!r}"
                )

    graph: dict[str, list[str]] = {tech["id"]: list(tech["prerequisites"]) for tech in project.techs}
    cycle = find_cycle(graph)
    if cycle is not None:
        problems.error("tech.cycle", "technology DAG cycle: " + " -> ".join(cycle))

    for recipe_id in project.starting_recipes:
        if recipe_id not in recipe_ids:
            problems.error(
                "tech.starting_recipe", f"startingUnlocks: unknown recipe {recipe_id!r}"
            )

    # 每条配方必须恰好被「初始解锁 + 某个科技」覆盖一次。
    coverage = {recipe_id: 0 for recipe_id in recipe_ids}
    for recipe_id in project.starting_recipes:
        if recipe_id in coverage:
            coverage[recipe_id] += 1
    for tech in project.techs:
        for recipe_id in tech["unlocks"]["recipes"]:
            if recipe_id in coverage:
                coverage[recipe_id] += 1
    missing = sorted(recipe_id for recipe_id, count in coverage.items() if count == 0)
    duplicated = sorted(recipe_id for recipe_id, count in coverage.items() if count > 1)
    if missing:
        problems.error(
            "tech.coverage",
            f"{len(missing)} recipe(s) are neither starting nor unlocked: {missing}",
        )
    if duplicated:
        problems.error(
            "tech.coverage",
            f"{len(duplicated)} recipe(s) are unlocked more than once: {duplicated}",
        )

    route_counts: dict[str, int] = {}
    for tech in project.techs:
        route_counts[tech["route"]] = route_counts.get(tech["route"], 0) + 1
    for route in ("power", "logistics", "materials"):
        count = route_counts.get(route, 0)
        if count < MIN_TECHS_PER_ROUTE:
            problems.error(
                "tech.route_count",
                f"route {route!r} has {count} tech(s), expected >= {MIN_TECHS_PER_ROUTE}",
            )
        roots = [tech["id"] for tech in project.techs if tech["route"] == route and not tech["prerequisites"]]
        if not roots:
            problems.error("tech.route_root", f"route {route!r} has no root tech")

    # 科技解锁的替代配方必须真的存在；已在上面的引用检查覆盖。
    return tech_by_id


def validate_project(project: ProjectData) -> Problems:
    problems = Problems()

    for key in ("items", "machines", "recipes", "techs"):
        entries = getattr(project, key)
        duplicates = _duplicates(entries)
        if duplicates:
            problems.error("id.duplicate", f"duplicate {key} id(s): {duplicates}")

    for key, minimum in MIN_COUNTS.items():
        count = len(getattr(project, key))
        if count < minimum:
            problems.error(
                "count.minimum", f"{key}: {count} entries, expected >= {minimum}"
            )

    item_ids = {item["id"] for item in project.items}
    recipe_ids = {recipe["id"] for recipe in project.recipes}
    machine_by_id = {machine["id"]: machine for machine in project.machines}

    item_by_id = _check_items(project, problems)
    _check_machines(project, item_by_id, {r["id"]: r for r in project.recipes}, problems)
    recipe_by_id = _check_recipes(project, item_ids, machine_by_id, problems)
    _check_techs(project, recipe_ids, problems)

    # 配方 id 与机器 id 同名是建造配方的约定；这里提示没有建造配方的手搓机器。
    for machine in project.machines:
        build = recipe_by_id.get(machine["id"])
        if build is None:
            continue
        if machine["id"] not in {entry["item"] for entry in build["outputs"]}:
            problems.error(
                "machine.build_recipe",
                f"machine {machine['id']}: recipe with the same id does not output the building",
            )
    return problems


# ---------------------------------------------------------------------------
# 报告
# ---------------------------------------------------------------------------

def _route_stats(project: ProjectData) -> dict[str, int]:
    stats: dict[str, int] = {}
    for tech in project.techs:
        stats[tech["route"]] = stats.get(tech["route"], 0) + 1
    return stats


def build_summary(project: ProjectData) -> dict[str, Any]:
    try:
        depths = tech_depths(project.techs) if project.techs else {}
        max_depth = max(depths.values()) if depths else 0
    except ValueError:
        # 数据有环时仍要打印其余检查结果；环本身由 validate_project 报错。
        max_depth = 0
    standard_belt_ids = {f"belt_t{tier}" for tier in range(1, EXPECTED_BELT_TIERS + 1)}
    belts = [
        {
            "id": machine["id"],
            "tier": machine["belt"]["tier"],
            "speedPerSecond": machine["belt"]["speedPerSecond"],
        }
        for machine in project.machines
        if machine["kind"] == "belt" and machine["id"] in standard_belt_ids
    ]
    belts.sort(key=lambda entry: entry["tier"])
    belt_placeholders = [
        machine["id"] for machine in project.machines
        if machine["kind"] == "belt" and machine["id"] not in standard_belt_ids
    ]
    alt_count = sum(1 for recipe in project.recipes if recipe.get("alternativeOf"))
    return {
        "counts": {
            "items": len(project.items),
            "machines": len(project.machines),
            "machineKinds": len({machine["kind"] for machine in project.machines}),
            "recipes": len(project.recipes),
            "techs": len(project.techs),
            "alternativeRecipes": alt_count,
            "startingRecipes": len(project.starting_recipes),
        },
        "techByRoute": _route_stats(project),
        "maxTechDepth": max_depth,
        "belts": belts,
        "beltPlaceholders": belt_placeholders,
    }


def print_report(project: ProjectData, problems: Problems, summary: dict[str, Any], *, full: bool) -> None:
    counts = summary["counts"]
    print("world 数据校验")
    print(f"  data: {project.data_dir}")
    print("  schema: JSON Schema draft-07（受控子集，未知关键字会报错）")
    print()
    print("  table        count  minimum")
    for key, label in (
        ("items", "items"),
        ("machines", "machines"),
        ("recipes", "recipes"),
        ("techs", "techs"),
    ):
        print(f"  {label:<12} {counts[key]:>5}  {MIN_COUNTS[key]:>7}")
    print(f"  machine kinds {counts['machineKinds']:>4}  {len(MACHINE_KINDS):>7}")
    print()
    print(
        "  科技路线: "
        + ", ".join(f"{route}={summary['techByRoute'].get(route, 0)}" for route in ("power", "logistics", "materials"))
        + f"（总 {counts['techs']}，最大深度 {summary['maxTechDepth']}）"
    )
    print(
        "  配方: "
        f"{counts['recipes']} 条（替代 {counts['alternativeRecipes']}，初始解锁 {counts['startingRecipes']}）"
    )
    print(
        "  传送带: "
        + ", ".join(f"{belt['id']}(tier={belt['tier']}, {belt['speedPerSecond']}/s)" for belt in summary["belts"])
        + (
            "；流量控制占位（同档直通）: " + ", ".join(summary["beltPlaceholders"])
            if summary["beltPlaceholders"]
            else ""
        )
    )

    if problems.warnings:
        print()
        print(f"  警告 {len(problems.warnings)} 条:")
        for message in problems.warnings:
            print(f"    [WARN] {message}")

    if problems.errors:
        print()
        print(f"  错误 {len(problems.errors)} 条:")
        for message in problems.errors:
            print(f"    [FAIL] {message}")
    else:
        print()
        print("  [OK] 全部检查通过")

    if full and not problems.errors:
        print()
        print("  提示: 生成头用 python Tools/gen_data_header.py，CI 用 --check 只输出摘要。")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="world 数据表校验器（仅标准库）",
    )
    parser.add_argument("--data", default=str(DEFAULT_DATA_DIR), help="Data 目录，默认仓库内 Data/")
    parser.add_argument("--check", action="store_true", help="CI 模式：只输出摘要，失败返回 1")
    parser.add_argument("--json", action="store_true", help="输出机器可读的 JSON 摘要")
    parser.add_argument("--quiet", action="store_true", help="只输出最终结论")
    args = parser.parse_args(argv)

    # 保证 Windows 控制台不会因编码问题崩掉。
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
        print("校验失败：数据无法加载。")
        return 1

    problems = validate_project(project)
    summary = build_summary(project)

    if args.json:
        payload = {
            "ok": not problems.errors,
            "summary": summary,
            "warnings": problems.warnings,
            "errors": problems.errors,
        }
        print(json.dumps(payload, ensure_ascii=False, indent=2))
        return 0 if not problems.errors else 1

    if args.quiet:
        if problems.errors:
            print(f"[FAIL] world data: {len(problems.errors)} error(s)")
        else:
            print(
                f"[OK] world data: {counts_text(summary)}"
            )
        return 0 if not problems.errors else 1

    print_report(project, problems, summary, full=not args.check)
    return 0 if not problems.errors else 1


def counts_text(summary: dict[str, Any]) -> str:
    counts = summary["counts"]
    return (
        f"{counts['items']} items / {counts['machines']} machines ({counts['machineKinds']} kinds) / "
        f"{counts['recipes']} recipes / {counts['techs']} techs"
    )


if __name__ == "__main__":
    raise SystemExit(main())
