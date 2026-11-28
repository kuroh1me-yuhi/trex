# -*- coding: utf-8 -*-
"""Assemble Art/MachineDesigns/endfield/manifest.json from Tools/art/endfield/_meta/<id>.json.
Only machines actually built by proto_build.py are listed; pending machines are listed as pending.
Run: python -X utf8 make_manifest_v2.py
"""
import json, os, datetime

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
META_DIR = os.path.join(ROOT, "Tools", "art", "endfield", "_meta")
OUT = os.path.join(ROOT, "Art", "MachineDesigns", "endfield", "manifest.json")

BUILT = ["furnace", "assembler"]
PENDING_T1 = ["miner", "crusher", "foundry", "chemical_plant", "storage_tank", "generator"]
PENDING_T2 = ["assembler_2", "furnace_2", "crusher_2", "chemical_plant_2", "storage_tank_2"]

machines = []
for mid in BUILT:
    with open(os.path.join(META_DIR, mid + ".json"), encoding="utf-8") as f:
        m = json.load(f)
    machines.append({
        "defid": m["id"],
        "name_cn": m["name"],
        "variant": "t1",
        "footprint_cells": [m["footprint"]["width"], m["footprint"]["height"]],
        "tile_m": m["tile_m"],
        "inset_m": m["inset_m"],
        "lods": {"LOD0": m["LOD0"], "LOD1": m["LOD1"]},
        "preview": "Art/MachineDesigns/endfield/" + m["preview"],
        "verify_stats": "Art/MachineDesigns/endfield/_stats/verify_v2.json",
        "build_script": m["build_script"],
        "verify_script": m["verify_script"],
    })

manifest = {
    "schemaVersion": "S41b-v2-partial-1",
    "generated_utc": datetime.datetime.utcnow().isoformat() + "Z",
    "status": "PARTIAL: prototype only. 2 of 8 T1 built (furnace, assembler). 6 T1 and 5 T2 not built. "
              "The earlier batch (commit d5a20f9) is rejected and archived in Art/MachineDesigns/endfield/_rejected_attempt1/.",
    "tile_source": "Source/FactoryGame/Private/SimRuntime.h: TileSizeCm = 100 (1 tile = 1 m)",
    "tile_m": 1.0,
    "inset_m": 0.05,
    "units": "metres, Z up, origin bottom-centre, base at z=0",
    "budgets": {"LOD0_T1_max_tris": 6000, "LOD0_T2_max_tris": 9000, "LOD1_max_tris": 1500, "material_slots_max": 2},
    "built": machines,
    "pending_t1": PENDING_T1,
    "pending_t2": PENDING_T2,
    "known_defects": [
        "GLB files are ~30 MB each: textures are embedded as uncompressed 2K JPEG (6 maps per material). Not production-sized; needs 1K or compressed textures.",
        "furnace LOD0 bbox x = [-0.95, 0.98] m, i.e. 1.93 m wide; the inset footprint is 1.90 m, so it overhangs about 0.03 m.",
        "Shader-side grading applied to MAT_A base colour (desaturate, brighten, contrast down); this deviates from the raw CC0 map and must be signed off.",
        "Silhouettes still lean on primitive cylinders and boxes (assembler is essentially a box stack). Fails the Endfield-style shape self-check.",
    ],
    "footprint_brief_mismatch": "Data/machines.json T2 footprints differ from the task brief: assembler_2 4x4, furnace_2 3x3, crusher_2 3x3, storage_tank_2 3x3, chemical_plant_2 4x4. Brief said T2 share the base model; this must be reconciled before T2 work.",
}

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8", newline="\n") as f:
    json.dump(manifest, f, ensure_ascii=False, indent=2)
print("wrote", OUT, "built:", len(machines))
