"""E2b v2 - D: re-derive the oversize shrub card at a multiple-of-4 size and re-import it.

`baked_shrub_01_a` is 4656x4096; the E2a pass shrank it to 4096x3603, and 3603 is odd, so UE
could not block-compress it and fell back to B8G8R8A8 (= 59 MB per map, 118 MB for D+N).
4096x3600 is a multiple of 4 (and of 8), so BC7/BC5 apply. This script re-derives both maps from
the original staging PNGs, re-imports them over the existing assets, re-applies the card texture
settings and reports what it wrote.

It also dumps M_GroundTerrain's parameters (the E2b ground macro-variation work needs them).

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
    -ExecutePythonScript=Tools/art/e2b_v2_fix_shrub.py -unattended -nullrhi -nosplash -stdout
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC = PROJECT_DIR + "/ArtStaging/S47_Vegetation/baked_cards/baked_shrub_01_a"
DERIVED = PROJECT_DIR + "/build/e2b/derived"
OUT = PROJECT_DIR + "/build/e2b/v2_fix.json"
MEL = unreal.MaterialEditingLibrary
D = {"ok": False, "errors": [], "maps": [], "material": {}}

TARGET = (4096, 3600)


def log(msg):
    print("E2B_V2 " + str(msg))
    unreal.log("E2B_V2 " + str(msg))


os.makedirs(DERIVED, exist_ok=True)

JOBS = [
    ("D", "albedo.png", "T_baked_shrub_01_a_D",
     {"srgb": True, "compression": "TC_BC7", "no_alpha": False, "group": "WORLD", "flip": False}),
    ("N", "normal.png", "T_baked_shrub_01_a_N",
     {"srgb": False, "compression": "TC_NORMALMAP", "no_alpha": True,
      "group": "WORLD_NORMAL_MAP", "flip": True}),
]

for suffix, src_name, asset_name, settings in JOBS:
    # the resize itself is done by the DSH python (Pillow), because the UE python has no PIL:
    # build/e2b/derived/T_baked_shrub_01_a_{D,N}.png at 4096x3600, multiple of 4.
    dst = os.path.join(DERIVED, asset_name + ".png")
    if not os.path.exists(dst):
        D["errors"].append("derived map missing (run the DSH resize step first): " + dst)
        continue
    row = {"map": suffix, "asset": asset_name, "to": list(TARGET), "derived": dst,
           "bytes": os.path.getsize(dst)}

    task = unreal.AssetImportTask()
    task.set_editor_property("filename", dst.replace("/", "\\"))
    task.set_editor_property("destination_path", "/Game/Environment/Cards")
    task.set_editor_property("destination_name", asset_name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", False)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])

    tex = unreal.load_asset("/Game/Environment/Cards/" + asset_name)
    if not isinstance(tex, unreal.Texture2D):
        D["errors"].append("reimport produced no Texture2D: " + asset_name)
        D["maps"].append(row)
        continue
    tex.set_editor_property("srgb", settings["srgb"])
    tex.set_editor_property("compression_settings",
                            getattr(unreal.TextureCompressionSettings, settings["compression"]))
    tex.set_editor_property("compression_no_alpha", settings["no_alpha"])
    tex.set_editor_property("lod_group", getattr(unreal.TextureGroup, "TEXTUREGROUP_" + settings["group"]))
    try:
        tex.set_editor_property("flip_green_channel", settings["flip"])
    except Exception as exc:  # noqa: BLE001
        D["errors"].append("flip_green %s: %r" % (asset_name, exc))
    try:
        tex.set_editor_property("mip_gen_settings",
                                unreal.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
    except Exception as exc:  # noqa: BLE001
        D["errors"].append("mip %s: %r" % (asset_name, exc))
    unreal.EditorAssetLibrary.save_loaded_asset(tex)
    tex = unreal.load_asset("/Game/Environment/Cards/" + asset_name)
    row.update({
        "srgb": bool(tex.get_editor_property("srgb")),
        "compression": str(tex.get_editor_property("compression_settings")),
        "no_alpha": bool(tex.get_editor_property("compression_no_alpha")),
        "mip": str(tex.get_editor_property("mip_gen_settings")),
        "size": [int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())],
        "uasset_bytes": os.path.getsize(PROJECT_DIR + "/Content/Environment/Cards/" + asset_name +
                                        ".uasset"),
    })
    D["maps"].append(row)
    log("reimported %s -> %s %s bytes" % (asset_name, list(TARGET), row["uasset_bytes"]))

# ---- ground material probe (macro variation work) ----------------------------
ground = unreal.load_asset("/Game/Environment/Materials/M_GroundTerrain")
if isinstance(ground, unreal.Material):
    params = {"scalars": {}, "vectors": {}, "textures": {}}
    for expr in MEL.get_material_expressions(ground):
        cls = expr.get_class().get_name()
        try:
            name = str(expr.get_editor_property("parameter_name"))
        except Exception:  # noqa: BLE001
            continue
        if cls == "MaterialExpressionScalarParameter":
            params["scalars"][name] = round(float(expr.get_editor_property("default_value")), 4)
        elif cls == "MaterialExpressionVectorParameter":
            c = expr.get_editor_property("default_value")
            params["vectors"][name] = [round(c.r, 3), round(c.g, 3), round(c.b, 3)]
        elif cls in ("MaterialExpressionTextureSampleParameter2D",
                     "MaterialExpressionTextureObjectParameter"):
            tex = expr.get_editor_property("texture")
            params["textures"][name] = tex.get_name() if tex else None
    D["material"] = {"name": ground.get_name(), "nodes": len(MEL.get_material_expressions(ground)),
                     "params": params}
    log("M_GroundTerrain nodes=%d scalars=%d textures=%d"
        % (D["material"]["nodes"], len(params["scalars"]), len(params["textures"])))
else:
    D["errors"].append("M_GroundTerrain missing")

D["ok"] = not D["errors"]
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
log("wrote %s ok=%s" % (OUT, D["ok"]))
unreal.SystemLibrary.quit_editor()
