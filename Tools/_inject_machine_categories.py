#!/usr/bin/env python3
"""一次性脚本：给 Data/machines.json 每台机器注入 category/group/size 字段。
按 machine id 精确锚定 name 行后插入，保留文件其余格式不变。"""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PATH = ROOT / "Data" / "machines.json"

# id -> (category, group, size)
MAPPING = {
    "miner":             ("machine", "shaping",   "small"),
    "furnace":           ("machine", "reaction",  "small"),
    "assembler":         ("machine", "synthesis", "large"),
    "crusher":           ("machine", "shaping",   "small"),
    "foundry":           ("machine", "shaping",   "large"),
    "chemical_plant":    ("machine", "reaction",  "large"),
    "belt_t1":           ("machine", "other",     "small"),
    "belt_t2":           ("machine", "other",     "small"),
    "belt_t3":           ("machine", "other",     "small"),
    "inserter":          ("machine", "other",     "small"),
    "generator":         ("machine", "power",     "large"),
    "power_pole":        ("machine", "power",     "small"),
    "storage_tank":      ("machine", "storage",   "small"),
    "chest":             ("machine", "storage",   "small"),
    "lab":               ("machine", "synthesis", "large"),
    "gun_turret":        ("machine", "other",     "small"),
    "wall":              ("building", "other",    "small"),
    "launch_pad":        ("building", "other",    "mega"),
    "orbital_core":      ("machine", "storage",   "orbital"),
    "solar_satellite":   ("machine", "power",     "orbital"),
    "asteroid_miner":    ("machine", "shaping",   "orbital"),
    "drone_port":        ("machine", "storage",   "orbital"),
    "space_elevator":    ("building", "storage",  "mega"),
    "particle_collider": ("machine", "reaction",  "mega"),
    "restart_array_node":("machine", "synthesis", "mega"),
    "assembler_2":       ("machine", "synthesis", "large"),
    "furnace_2":         ("machine", "reaction",  "large"),
    "crusher_2":         ("machine", "shaping",   "large"),
    "storage_tank_2":    ("machine", "storage",   "large"),
    "chemical_plant_2":  ("machine", "reaction",  "large"),
    "refinery":          ("machine", "reaction",  "large"),
    "splitter":          ("machine", "other",     "small"),
    "merger":            ("machine", "other",     "small"),
    "pipe_t1":           ("machine", "other",     "small"),
    "pipe_t2":           ("machine", "other",     "small"),
    "pipe_t3":           ("machine", "other",     "small"),
    "pipe_pump":         ("machine", "other",     "small"),
}

text = PATH.read_text(encoding="utf-8")

for mid, (category, group, size) in MAPPING.items():
    # 锚定该机器 id 后的 name 行；只替换第一次出现，避免误伤别处。
    pattern = re.compile(
        r'("id": "' + re.escape(mid) + r'",\n\s*"name": "[^"]*",\n)'
    )
    match = pattern.search(text)
    if match is None:
        raise SystemExit(f"[FAIL] cannot locate machine block: {mid}")
    insert = (
        f'      "category": "{category}",\n'
        f'      "group": "{group}",\n'
        f'      "size": "{size}",\n'
    )
    text = text[: match.end(1)] + insert + text[match.end(1) :]

PATH.write_text(text, encoding="utf-8", newline="\n")

# 校验：JSON 合法 + 37 台全有字段
data = json.loads(PATH.read_text(encoding="utf-8"))
machines = data["machines"]
missing = [m["id"] for m in machines if not all(k in m for k in ("category", "group", "size"))]
print(f"[OK] injected {len(machines)} machines; missing={missing}")
