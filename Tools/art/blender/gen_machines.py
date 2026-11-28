"""world - S7.5 machine asset generator (Blender 4.5 LTS, headless).

Builds every machine in Data/machines.json from the shared kit in artkit.py and
writes one FBX per machine containing:

  SM_<Name>        LOD0  (chamfered, triangulated, transforms applied)
  SM_<Name>_LOD1   LOD1  (same silhouette, no small details, fewer cylinder segments)
  UCX_<Name>_00/01 authored convex collision hulls

Units: 1 Blender unit = 1 m, Z-up, origin = footprint centre, base at Z = 0.
UE import (Tools/art/ue_import.py) turns these into StaticMesh + LOD1 + collision,
so the whole roster is rebuildable from this one script.

Usage:
  blender.exe -b -P Tools/art/blender/gen_machines.py -- --out Art/Machines --manifest Art/manifest.json
"""

import argparse
import hashlib
import json
import os
import sys

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import artkit  # noqa: E402


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    parser = argparse.ArgumentParser(description="world S7.5 machine asset generator")
    parser.add_argument("--out", required=True, help="output directory for the FBX files")
    parser.add_argument("--manifest", required=True, help="path of the JSON manifest")
    parser.add_argument("--only", default="", help="optional comma separated subset of machine keys")
    return parser.parse_args(argv)


def mesh_bounds(obj):
    xs = [v.co.x for v in obj.data.vertices]
    ys = [v.co.y for v in obj.data.vertices]
    zs = [v.co.z for v in obj.data.vertices]
    return {
        "min": [round(min(xs), 4), round(min(ys), 4), round(min(zs), 4)],
        "max": [round(max(xs), 4), round(max(ys), 4), round(max(zs), 4)],
        "size": [round(max(xs) - min(xs), 4), round(max(ys) - min(ys), 4), round(max(zs) - min(zs), 4)],
    }


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def build_hulls(asset_name, footprint, height):
    """Two authored convex hulls: the footprint base slab and the housing box."""
    fw, fh = footprint
    hulls = []
    slab_h = min(height, 0.45)
    hulls.append(("UCX_%s_00" % asset_name, (fw - 0.12, fh - 0.12, slab_h), slab_h * 0.5))
    body_h = max(0.30, height - slab_h - 0.15)
    hulls.append(("UCX_%s_01" % asset_name, (fw - 0.30, fh - 0.30, body_h), slab_h + body_h * 0.5))
    objects = []
    for name, size, center_z in hulls:
        objects.append(artkit.box(name, (0.0, 0.0, center_z), size, "M_Dark"))
    return objects


def delete_objects(objects):
    for obj in objects:
        if obj and obj.name in bpy.data.objects:
            bpy.data.objects.remove(obj, do_unlink=True)


def main():
    args = parse_args()
    artkit.clear_scene()

    keys = [k.strip() for k in args.only.split(",") if k.strip()] or list(artkit.MACHINES.keys())
    os.makedirs(args.out, exist_ok=True)
    records = []

    for key in keys:
        spec = artkit.MACHINES[key]
        asset = spec["asset"]
        lod0 = artkit.build_machine(key, lod=0)
        lod1 = artkit.build_machine(key, lod=1)
        bounds0 = mesh_bounds(lod0)
        bounds1 = mesh_bounds(lod1)
        height = bounds0["size"][2]
        hulls = build_hulls(asset, spec["footprint"], height)
        path = os.path.join(args.out, asset + ".fbx")
        artkit.export_fbx([lod0, lod1] + hulls, path)
        record = {
            "key": key,
            "asset": asset,
            "footprint": list(spec["footprint"]),
            "lod0": {"tris": artkit.tri_count(lod0), "verts": len(lod0.data.vertices),
                     "size": bounds0["size"]},
            "lod1": {"tris": artkit.tri_count(lod1), "verts": len(lod1.data.vertices),
                     "size": bounds1["size"]},
            "collision": {"hulls": len(hulls), "names": [h.name for h in hulls]},
            "materials": [slot.material.name for slot in lod0.material_slots],
            "file": "Art/Machines/" + asset + ".fbx",
            "bytes": os.path.getsize(path),
            "sha256": sha256_of(path),
        }
        records.append(record)
        print("GEN_MACHINE %s tris=%d/%d hulls=%d bytes=%d" % (
            asset, record["lod0"]["tris"], record["lod1"]["tris"], record["collision"]["hulls"],
            record["bytes"]))
        delete_objects([lod0, lod1] + hulls)

    records.sort(key=lambda r: r["key"])
    manifest = {
        "generator": "Tools/art/blender/gen_machines.py",
        "blender": bpy.app.version_string,
        "units": "1 blender unit = 1 m; Z-up; transforms applied",
        "axes": "FBX export: axis_forward=-Y, axis_up=Z, apply_unit_scale=True, FBX_SCALE_ALL",
        "origin": "footprint centre in XY, base at Z=0 (UE: Z = ground)",
        "style": "white-grey body + dark machinery + bare metal + cyan emissive accent; low-poly hard surface",
        "materials": list(artkit.MATERIALS.keys()),
        "machines": records,
        "totals": {
            "machines": len(records),
            "lod0Tris": sum(r["lod0"]["tris"] for r in records),
            "lod1Tris": sum(r["lod1"]["tris"] for r in records),
            "collisionHulls": sum(r["collision"]["hulls"] for r in records),
            "bytes": sum(r["bytes"] for r in records),
        },
    }
    os.makedirs(os.path.dirname(os.path.abspath(args.manifest)), exist_ok=True)
    with open(args.manifest, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)

    totals = manifest["totals"]
    print("GEN_MACHINES_OK machines=%d lod0_tris=%d lod1_tris=%d hulls=%d bytes=%d manifest=%s" % (
        totals["machines"], totals["lod0Tris"], totals["lod1Tris"], totals["collisionHulls"],
        totals["bytes"], args.manifest))


main()
