"""world - E4: import the S48 water textures and probe the material-expression API.

A. imports (idempotent, replace_existing):
     T_WaterNormal_01_1024 -> /Game/Environment/Water/Textures  (TC_NORMALMAP, sRGB off, flip G)
     T_WaterNormal_02_1024 -> same
     T_WaterFoam_512       -> same (TC_MASKS, sRGB off)
B. probe: which MaterialExpression classes this engine build exposes (needed by
   make_e4_water_materials.py), plus the enum members for blend mode / shading model.
C. probe: the /Game/Water/M_Water_PT legacy material (not used, only reported).

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=E:/gameset/Tools/art/import_e4_water.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e4/import_water.log
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
S48 = PROJECT_DIR + "/ArtStaging/S48_Materials/generated"
OUT = "/Game/Environment/Water/Textures"
REPORT = PROJECT_DIR + "/build/e4/water_import_report.json"

TEXTURES = [
    # name, source, kind
    ("T_WaterNormal_01_1024", S48 + "/T_WaterNormal_01_1024.png", "normal"),
    ("T_WaterNormal_02_1024", S48 + "/T_WaterNormal_02_1024.png", "normal"),
    ("T_WaterFoam_512", S48 + "/T_WaterFoam_512.png", "mask"),
]

DATA = {"textures": [], "probe": {}, "errors": [], "legacy": {}}


def log(msg):
    text = "E4_IMPORT " + str(msg)
    print(text)
    unreal.log(text)


def warn(msg):
    DATA["errors"].append(str(msg))
    text = "E4_IMPORT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


def try_set(asset, name, value):
    try:
        asset.set_editor_property(name, value)
        return True
    except Exception as exc:  # noqa: BLE001
        warn(f"{asset.get_name()}: {name}={value!r} rejected ({exc})")
        return False


def import_texture(source, name, kind):
    if not os.path.isfile(source):
        warn(f"missing source {source}")
        return None
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", source)
    task.set_editor_property("destination_path", OUT)
    task.set_editor_property("destination_name", name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    asset = unreal.load_asset(f"{OUT}/{name}")
    if asset is None:
        warn(f"import produced nothing: {OUT}/{name}")
        return None
    if kind == "normal":
        try_set(asset, "compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        try_set(asset, "srgb", False)
        for prop in ("flip_green_channel", "b_flip_green_channel"):
            name_ok = try_set(asset, prop, True)
            if name_ok:
                DATA.setdefault("flip_prop", prop)
                break
    else:
        try_set(asset, "compression_settings", unreal.TextureCompressionSettings.TC_GRAYSCALE)
        try_set(asset, "srgb", False)
        for prop in ("address_x", "address_y"):
            try_set(asset, prop, unreal.TextureAddress.TA_WRAP)
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False)
    except Exception as exc:  # noqa: BLE001
        warn(f"{name}: save failed ({exc})")

    def read(prop):
        try:
            return str(asset.get_editor_property(prop))
        except Exception as exc:  # noqa: BLE001
            return f"<{exc}>"

    entry = {
        "name": name,
        "asset": f"{OUT}/{name}",
        "compression": read("compression_settings"),
        "srgb": read("srgb"),
        "flip_green": read("flip_green_channel"),
        "size": f"{read('blueprint_get_size_x')}x{read('blueprint_get_size_y')}",
        "never_stream": read("never_stream"),
    }
    log(f"texture {name} compression={entry['compression']} srgb={entry['srgb']} "
        f"flipG={entry['flip_green']} size={entry['size']}")
    return entry


def probe_classes():
    names = sorted(n for n in dir(unreal) if n.startswith("MaterialExpression"))
    keys = [
        "BlendAngleCorrectedNormals", "SceneDepth", "PixelDepth", "DepthFade", "Fresnel",
        "Panner", "Time", "TextureSampleParameter2D", "TextureObjectParameter",
        "Custom", "WorldPosition", "VertexNormalWS", "CameraVectorWS", "ReflectionVectorWS",
        "ScreenPosition", "SceneTexelSize", "DotProduct", "AppendVector", "LinearInterpolate",
        "Power", "OneMinus", "Saturate", "Clamp", "Multiply", "Add", "Subtract", "Divide",
        "ScalarParameter", "VectorParameter", "Constant", "Constant2Vector", "Sine", "Cosine",
        "ComponentMask", "If", "Abs", "Frac", "VertexInterpolator", "MaterialFunctionCall",
    ]
    found = {k: sorted(n for n in names if k.lower() in n.lower()) for k in keys}
    DATA["probe"]["expressions"] = {k: v for k, v in found.items() if v}
    DATA["probe"]["missing"] = [k for k, v in found.items() if not v]
    DATA["probe"]["count_all"] = len(names)
    log("probe expressions: " + json.dumps(DATA["probe"]["expressions"], sort_keys=True))
    log("probe missing: " + json.dumps(DATA["probe"]["missing"]))

    # enum members that the builder needs
    for enum_name in ("BlendMode", "MaterialShadingModel", "TranslucencyLightingMode",
                      "MaterialDomain", "MaterialProperty", "MaterialExpressionSceneDepth"):
        try:
            enum = getattr(unreal, enum_name)
            members = [m for m in dir(enum) if not m.startswith("_")]
            DATA["probe"][enum_name] = members
        except Exception as exc:  # noqa: BLE001
            DATA["probe"][enum_name] = f"<{exc}>"
    log("probe enums: " + json.dumps(
        {k: v for k, v in DATA["probe"].items() if k in
         ("BlendMode", "MaterialShadingModel", "TranslucencyLightingMode")}, sort_keys=True))

    # scene depth node: find its input pin names / properties
    try:
        mat = unreal.load_asset("/Game/Water/M_Water_PT")
        if mat is not None:
            exprs = unreal.MaterialEditingLibrary.get_material_expressions(mat)
            DATA["legacy"] = {
                "expressions": len(exprs),
                "classes": sorted({e.get_class().get_name() for e in exprs}),
                "blend": str(mat.get_editor_property("blend_mode")),
                "shading": str(mat.get_editor_property("shading_model")),
            }
            log("legacy M_Water_PT: " + json.dumps(DATA["legacy"], sort_keys=True))
    except Exception as exc:  # noqa: BLE001
        warn(f"legacy probe: {exc}")


def main():
    os.makedirs(PROJECT_DIR + "/build/e4", exist_ok=True)
    DATA["flip_prop"] = None
    for name, source, kind in TEXTURES:
        entry = import_texture(source, name, kind)
        if entry is not None:
            DATA["textures"].append(entry)
    probe_classes()
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2)
    log(f"textures={len(DATA['textures'])} errors={len(DATA['errors'])} report={REPORT}")


main()
