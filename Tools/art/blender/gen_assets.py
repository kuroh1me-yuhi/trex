"""Rebuild the complete world art-staging asset set.

Outputs one FBX per asset into ArtStaging/{Machines,Nodes,Props,Enemies}, with:

* machine LOD0 in the 8k-20k triangle band;
* machine LOD1 at approximately 20 percent of LOD0;
* authored UCX collision;
* atlas UVs and atlas-backed PBR materials;
* a root manifest containing the requested name/triangles/textures/collision data.

Usage:
  blender.exe -b -P Tools/art/blender/gen_assets.py -- \
      --out ArtStaging --textures ArtStaging/Textures \
      --manifest ArtStaging/manifest.json
"""

import argparse
import hashlib
import json
import math
import os
import sys
import time

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import artkit  # noqa: E402
import production_kit as kit  # noqa: E402


EXPECTED = {"Machines": 30, "Nodes": 10, "Props": 8, "Enemies": 6}


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    parser = argparse.ArgumentParser(description="world production art staging generator")
    parser.add_argument("--out", required=True, help="ArtStaging root")
    parser.add_argument("--textures", required=True, help="baked texture directory")
    parser.add_argument("--manifest", required=True, help="root manifest path")
    parser.add_argument("--only-category", default="",
                        help="optional comma separated subset: Machines,Nodes,Props,Enemies")
    parser.add_argument("--only-key", default="",
                        help="optional comma separated asset key subset for smoke/debug builds")
    parser.add_argument("--source-data", default="", help="optional Data/machines.json for key validation")
    return parser.parse_args(argv)


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def record_bounds(obj):
    return kit.bounds_record(obj)


def clear_collision_materials(hulls):
    for hull in hulls:
        hull.data.materials.clear()


def texture_manifest(textures_root):
    records = []
    for atlas, files in kit.TEXTURE_SETS.items():
        for channel, filename in files.items():
            path = os.path.join(textures_root, filename)
            records.append({
                "atlas": atlas,
                "channel": channel,
                "file": "Textures/" + filename,
                "resolution": [2048, 2048],
                "colorspace": "sRGB" if channel in ("basecolor", "emissive") else "Non-Color",
                "bytes": os.path.getsize(path),
                "sha256": sha256_of(path),
            })
    return records


def texture_paths(atlas):
    files = kit.TEXTURE_SETS[atlas]
    return {
        channel: "Textures/" + filename
        for channel, filename in files.items()
    }


def make_record(category, key, declared_kind, spec, lod0, lod1, atlas_uv, atlas_materials,
                filepath, hulls):
    lod0_tris = artkit.tri_count(lod0)
    lod1_tris = artkit.tri_count(lod1)
    lod_ratio = (float(lod1_tris) / lod0_tris) if lod0_tris else 0.0
    bounds0 = record_bounds(lod0)
    bounds1 = record_bounds(lod1)
    atlas0 = "trim" if category == "Machines" else "detail"
    atlas1 = "trim" if category == "Machines" else "detail"
    materials = sorted(set(atlas_materials[0] + atlas_materials[1]))
    return {
        "name": spec["asset"],
        "id": key,
        "kind": declared_kind,
        "category": category,
        "file": category + "/" + spec["asset"] + ".fbx",
        "triangles": {"lod0": lod0_tris, "lod1": lod1_tris},
        "tri": lod0_tris,
        "lod0": {
            "tris": lod0_tris,
            "verts": len(lod0.data.vertices),
            "bounds": bounds0,
            "texture_atlas": atlas0,
        },
        "lod1": {
            "tris": lod1_tris,
            "verts": len(lod1.data.vertices),
            "bounds": bounds1,
            "ratio": round(lod_ratio, 6),
            "texture_atlas": atlas1,
        },
        "textures": {
            "lod0": texture_paths(atlas0),
            "lod1": texture_paths(atlas1),
        },
        "texture": "Textures/" + kit.TEXTURE_SETS[atlas0]["basecolor"],
        "materials": materials,
        "collision": {
            "hulls": len(hulls),
            "names": [hull.name for hull in hulls],
            "type": "convex_box_UCX" if category == "Machines" else "primitive_box_UCX",
        },
        "uv": {
            "lod0": atlas_uv["uv0"],
            "lod1": atlas_uv["uv1"],
        },
        "features": kit.feature_list(0) if category == "Machines" else [],
        "bytes": os.path.getsize(filepath),
        "sha256": sha256_of(filepath),
    }


def export_pair(category, key, declared_kind, spec, out_root, textures_root):
    if category == "Machines":
        lod0, lod1, material_data = kit.build_machine_pair(key, textures_root)
        atlas_materials = (material_data["materials0"], material_data["materials1"])
        uv_data = {"uv0": material_data["uv0"], "uv1": material_data["uv1"]}
        machine = True
    else:
        lod0, lod1, uv_data = kit.build_static_pair(spec)
        mats0 = kit.apply_atlas_materials(lod0, "detail", textures_root)
        mats1 = kit.apply_atlas_materials(lod1, "detail", textures_root)
        atlas_materials = (mats0, mats1)
        machine = False

    lo, hi = kit.object_bounds(lod0)
    hulls = kit.build_collision(spec["asset"], (lo, hi), machine=machine)
    clear_collision_materials(hulls)
    filepath = os.path.join(out_root, category, spec["asset"] + ".fbx")
    kit.export_asset([lod0, lod1] + hulls, filepath)
    record = make_record(
        category, key, declared_kind, spec, lod0, lod1, uv_data, atlas_materials, filepath, hulls
    )
    for obj in [lod0, lod1] + hulls:
        if obj.name in bpy.data.objects:
            bpy.data.objects.remove(obj, do_unlink=True)
    return record


def validate_machine_source(source_data):
    if not source_data or not os.path.isfile(source_data):
        return {
            "checked": False,
            "path": source_data or None,
            "note": "source JSON not supplied",
        }
    with open(source_data, "r", encoding="utf-8") as handle:
        data = json.load(handle)
    source_keys = [row.get("id") for row in data.get("machines", []) if row.get("id")]
    missing = sorted(set(source_keys) - set(kit.MACHINES))
    return {
        "checked": True,
        "path": os.path.relpath(source_data).replace("\\", "/"),
        "sourceCount": len(source_keys),
        "missingFromGenerator": missing,
        "extensions": sorted(set(kit.MACHINES) - set(source_keys)),
    }


def main():
    args = parse_args()
    started = time.time()
    out_root = os.path.abspath(args.out)
    textures_root = os.path.abspath(args.textures)
    manifest_path = os.path.abspath(args.manifest)
    requested = [value.strip() for value in args.only_category.split(",") if value.strip()]
    only_keys = [value.strip() for value in args.only_key.split(",") if value.strip()]
    categories = requested or list(EXPECTED.keys())
    unknown = sorted(set(categories) - set(EXPECTED))
    if unknown:
        raise ValueError("unknown category/categories: " + ", ".join(unknown))

    for atlas_files in kit.TEXTURE_SETS.values():
        for filename in atlas_files.values():
            path = os.path.join(textures_root, filename)
            if not os.path.isfile(path):
                raise FileNotFoundError("missing baked texture: " + path)

    artkit.clear_scene()
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 1.0
    scene.unit_settings.length_unit = "METERS"

    for category in categories:
        os.makedirs(os.path.join(out_root, category), exist_ok=True)

    source_kinds = {}
    if os.path.isfile(args.source_data):
        with open(args.source_data, "r", encoding="utf-8") as handle:
            source_rows = json.load(handle).get("machines", [])
        source_kinds = {
            row["id"]: row.get("kind", row["id"])
            for row in source_rows
            if row.get("id")
        }

    records = []
    counts = {}
    for category in categories:
        specs = kit.CATEGORIES[category]
        if only_keys:
            specs = {key: value for key, value in specs.items() if key in only_keys}
            if not specs:
                continue
        category_records = []
        for index, key in enumerate(sorted(specs.keys()), 1):
            spec = specs[key]
            declared_kind = source_kinds.get(key, key) if category == "Machines" else key
            record = export_pair(
                category, key, declared_kind, spec, out_root, textures_root
            )
            category_records.append(record)
            ratio = record["lod1"]["ratio"]
            print(
                "GEN_ASSET %s %02d/%02d %-20s tris=%5d/%5d ratio=%5.1f%% hulls=%d uv_overlap=%s bytes=%d"
                % (
                    category,
                    index,
                    len(specs),
                    record["name"],
                    record["triangles"]["lod0"],
                    record["triangles"]["lod1"],
                    ratio * 100.0,
                    record["collision"]["hulls"],
                    record["uv"]["lod0"]["non_overlapping"] and record["uv"]["lod1"]["non_overlapping"],
                    record["bytes"],
                ),
                flush=True,
            )
        counts[category] = len(category_records)
        records.extend(category_records)

    # On a partial run, retain prior records if a full manifest already exists.
    if requested and os.path.isfile(manifest_path):
        try:
            with open(manifest_path, "r", encoding="utf-8") as handle:
                old = json.load(handle)
            old_items = [item for item in old.get("items", []) if item.get("category") not in categories]
            records = old_items + records
        except (OSError, ValueError, TypeError):
            pass

    records.sort(key=lambda item: (item.get("category", ""), item.get("name", "")))
    by_category = {
        category: [item for item in records if item.get("category") == category]
        for category in EXPECTED
    }
    machine_records = by_category["Machines"]
    totals = {
        "assets": len(records),
        "machines": len(machine_records),
        "nodes": len(by_category["Nodes"]),
        "props": len(by_category["Props"]),
        "enemies": len(by_category["Enemies"]),
        "lod0Tris": sum(item["lod0"]["tris"] for item in records),
        "lod1Tris": sum(item["lod1"]["tris"] for item in records),
        "allTris": sum(item["lod0"]["tris"] + item["lod1"]["tris"] for item in records),
        "machineLod0Tris": sum(item["lod0"]["tris"] for item in machine_records),
        "machineLod1Tris": sum(item["lod1"]["tris"] for item in machine_records),
        "collisionHulls": sum(item["collision"]["hulls"] for item in records),
        "bytes": sum(item["bytes"] for item in records),
        "textures": len(texture_manifest(textures_root)),
    }
    manifest = {
        "schemaVersion": 2,
        "generator": "Tools/art/blender/gen_assets.py",
        "blender": bpy.app.version_string,
        "generatedUtc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "units": "1 Blender unit = 1 metre; FBX apply_unit_scale=True; applied transforms",
        "axes": "Z-up; FBX axis_forward=-Y, axis_up=Z",
        "origin": "footprint centre in XY, base at Z=0",
        "style": "low-poly hard-surface; PBR atlases; no Lumen/Nanite dependency",
        "machineTriangles": {"lod0": [8000, 20000], "lod1TargetRatio": 0.20},
        "expectedCounts": EXPECTED,
        "counts": counts,
        "sourceData": validate_machine_source(args.source_data),
        "textureSets": {
            "trim": texture_paths("trim"),
            "detail": texture_paths("detail"),
        },
        "textures": texture_manifest(textures_root),
        "items": records,
        "totals": totals,
        "elapsedSeconds": round(time.time() - started, 3),
    }
    os.makedirs(os.path.dirname(manifest_path), exist_ok=True)
    with open(manifest_path, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)

    print(
        "GEN_ASSETS_OK assets=%d machines=%d nodes=%d props=%d enemies=%d "
        "lod0_tris=%d lod1_tris=%d textures=%d hulls=%d seconds=%.2f manifest=%s"
        % (
            totals["assets"],
            totals["machines"],
            totals["nodes"],
            totals["props"],
            totals["enemies"],
            totals["lod0Tris"],
            totals["lod1Tris"],
            totals["textures"],
            totals["collisionHulls"],
            time.time() - started,
            manifest_path,
        ),
        flush=True,
    )


main()
