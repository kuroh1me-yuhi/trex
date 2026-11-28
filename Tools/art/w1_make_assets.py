# -*- coding: utf-8 -*-
"""W1 资产：十字草卡网格 + 水晶自发光材质（在 UE 编辑器内跑，不再是白模）。

为什么需要这一步：W1 的「草的十字交叉」要求「三角 x2 但实例数不变」，所以第二张垂直卡必须
是**几何**（同一个 HISM 实例里两张交叉面片），不能在 C++ 里再 AddInstance —— 那会把
world.veg.measure 的 nearCard 实例数翻倍，直接顶穿 12-16 万的门禁。引擎自带的
/Engine/BasicShapes/Plane 只有一张面片，因此这里生成一个 2 面片的网格资产。

同时生成 M_CrystalGlow + 两个 MI（青 = 水晶，紫 = 稀有矿），用来替换 SM_Node_CrystalGeode /
SM_Prop_CrystalFormation 这两个**无贴图白色低模**（用户「满地白色尖刺」）。

跑法（生成后保存资产）：
  "D:\\ue\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "E:\\gameset\\World.uproject" ^
      -ExecCmds="py E:/gameset/Tools/art/w1_make_assets.py; quit" -unattended -nosplash -nosound
"""
import json
import os
import struct
import traceback

import unreal

LOG = unreal.log
WARN = unreal.log_warning

MESH_DIR = "/Game/Environment/Meshes"
MAT_DIR = "/Game/Environment/Materials"
MI_DIR = "/Game/Environment/Materials/Instances"
MESH_NAME = "SM_VegCrossCard"
GLB_PATH = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()),
                        "Tools", "art", "w1_src", "SM_VegCrossCard.glb")

MEL = unreal.MaterialEditingLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()


# ---------------------------------------------------------------------------
# 1. the cross-card GLB (two quads, 90 deg apart, UV 0-1 per quad)
# ---------------------------------------------------------------------------
def write_cross_glb(path):
    """Two 100x100 quads crossing on the Y (height) axis.

    Quad A lies in the mesh XY plane (normal +Z), quad B in the ZY plane (normal +X), both
    centred on the origin, both 100 units tall in Y. That is exactly the /Engine/BasicShapes/
    Plane convention (X = width, Y = height, Z = normal) plus one extra quad, so every
    existing CardQuat() / bucket-scale path keeps working unchanged.
    """
    half = 50.0
    # (x, y, z, nx, ny, nz, u, v)
    verts = [
        # quad A - XY plane, normal +Z
        (-half, -half, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0),
        (half, -half, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0),
        (half, half, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0),
        (-half, half, 0.0, 0.0, 0.0, 1.0, 0.0, 1.0),
        # quad B - ZY plane, normal +X (the 90 deg cross quad)
        (0.0, -half, -half, 1.0, 0.0, 0.0, 0.0, 0.0),
        (0.0, -half, half, 1.0, 0.0, 0.0, 1.0, 0.0),
        (0.0, half, half, 1.0, 0.0, 0.0, 1.0, 1.0),
        (0.0, half, -half, 1.0, 0.0, 0.0, 0.0, 1.0),
    ]
    indices = [0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7]

    pos = b"".join(struct.pack("<3f", v[0], v[1], v[2]) for v in verts)
    nrm = b"".join(struct.pack("<3f", v[3], v[4], v[5]) for v in verts)
    uv = b"".join(struct.pack("<2f", v[6], v[7]) for v in verts)
    idx = b"".join(struct.pack("<H", i) for i in indices)

    offset = 0
    views = []
    for blob, target in ((pos, 34962), (nrm, 34962), (uv, 34962), (idx, 34963)):
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(blob), "target": target})
        offset += len(blob)
    binary = pos + nrm + uv + idx
    while len(binary) % 4:
        binary += b"\x00"

    doc = {
        "asset": {"version": "2.0", "generator": "w1_make_assets.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": MESH_NAME}],
        "meshes": [{"name": MESH_NAME, "primitives": [{
            "attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2},
            "indices": 3,
        }]}],
        "bufferViews": views,
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": len(verts), "type": "VEC3",
             "min": [-half, -half, -half], "max": [half, half, half]},
            {"bufferView": 1, "componentType": 5126, "count": len(verts), "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": len(verts), "type": "VEC2"},
            {"bufferView": 3, "componentType": 5123, "count": len(indices), "type": "SCALAR"},
        ],
        "buffers": [{"byteLength": len(binary)}],
    }
    js = json.dumps(doc, separators=(",", ":")).encode("utf-8")
    while len(js) % 4:
        js += b" "

    total = 12 + 8 + len(js) + 8 + len(binary)
    out = bytearray()
    out += struct.pack("<4sII", b"glTF", 2, total)
    out += struct.pack("<I4s", len(js), b"JSON") + js
    out += struct.pack("<I4s", len(binary), b"BIN\x00") + binary
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(out)
    LOG("[W1] wrote %s (%d bytes, 8 verts / 4 tris / 2 quads)" % (path, len(out)))


def import_cross_mesh():
    # Interchange nests a glTF mesh under <dest>/<name>/StaticMeshes/<name>, so probe both.
    nested = MESH_DIR + "/" + MESH_NAME + "/StaticMeshes/" + MESH_NAME
    full = MESH_DIR + "/" + MESH_NAME
    if unreal.EditorAssetLibrary.does_asset_exist(nested):
        full = nested
    elif unreal.EditorAssetLibrary.does_asset_exist(full):
        pass
    else:
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", GLB_PATH.replace("/", "\\"))
        task.set_editor_property("destination_path", MESH_DIR)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", True)
        task.set_editor_property("save", True)
        TOOLS.import_asset_tasks([task])
        full = nested if unreal.EditorAssetLibrary.does_asset_exist(nested) else full
    mesh = unreal.load_asset(full)
    if mesh is None:
        raise RuntimeError("cross mesh did not import: " + full)
    box = mesh.get_bounding_box()
    LOG("[W1] cross mesh %s bounds min=%s max=%s" % (full, box.min, box.max))
    return mesh, full


# ---------------------------------------------------------------------------
# 2. M_CrystalGlow + cyan / violet MIs
# ---------------------------------------------------------------------------
def new_material(name):
    path = MAT_DIR + "/" + name
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    mat = TOOLS.create_asset(name, MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        raise RuntimeError("create_asset failed: " + name)
    return mat


def new_mi(name, parent):
    path = MI_DIR + "/" + name
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    mi = TOOLS.create_asset(name, MI_DIR, unreal.MaterialInstanceConstant,
                            unreal.MaterialInstanceConstantFactoryNew())
    if mi is None:
        raise RuntimeError("create_asset failed: " + name)
    MEL.set_material_instance_parent(mi, parent)
    return mi


def build_crystal_material():
    mat = new_material("M_CrystalGlow")
    # Opaque surface material: a dark gem body plus a strong emissive so a crystal reads as
    # "there is something here" in shade, without ever being a white plastic blob.
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    mat.set_editor_property("two_sided", False)

    gem = MEL.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -900, -200)
    gem.set_editor_property("parameter_name", "GemColor")
    gem.set_editor_property("default_value", unreal.LinearColor(0.02, 0.55, 0.62, 1.0))

    dark = MEL.create_material_expression(mat, unreal.MaterialExpressionConstant, -900, 0)
    dark.set_editor_property("r", 0.06)          # body much darker than the glow

    body = MEL.create_material_expression(mat, unreal.MaterialExpressionMultiply, -600, -100)
    MEL.connect_material_expressions(gem, "", body, "A")
    MEL.connect_material_expressions(dark, "", body, "B")
    MEL.connect_material_property(body, "", unreal.MaterialProperty.MP_BASE_COLOR)

    glow = MEL.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -900, -400)
    glow.set_editor_property("parameter_name", "Glow")
    glow.set_editor_property("default_value", 2.5)
    emissive = MEL.create_material_expression(mat, unreal.MaterialExpressionMultiply, -600, -400)
    MEL.connect_material_expressions(gem, "", emissive, "A")
    MEL.connect_material_expressions(glow, "", emissive, "B")
    MEL.connect_material_property(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    rough = MEL.create_material_expression(mat, unreal.MaterialExpressionConstant, -900, 200)
    rough.set_editor_property("r", 0.18)
    MEL.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_asset(MAT_DIR + "/M_CrystalGlow")
    LOG("[W1] M_CrystalGlow built (GemColor x 0.06 = body, GemColor x Glow = emissive)")
    return mat


def make_gem_mi(name, master, color, glow):
    mi = new_mi(name, master)
    MEL.set_material_instance_vector_parameter_value(mi, "GemColor", unreal.LinearColor(*color))
    MEL.set_material_instance_scalar_parameter_value(mi, "Glow", glow)
    unreal.EditorAssetLibrary.save_asset(MI_DIR + "/" + name)
    LOG("[W1] %s color=%s glow=%.2f" % (name, color, glow))
    return mi


def main():
    write_cross_glb(GLB_PATH)
    _mesh, mesh_path = import_cross_mesh()
    LOG("[W1] MESH_PATH " + mesh_path)
    master = build_crystal_material()
    make_gem_mi("MI_CrystalGlow_Cyan", master, (0.02, 0.55, 0.62, 1.0), 2.5)     # 水晶
    make_gem_mi("MI_CrystalGlow_Violet", master, (0.34, 0.06, 0.62, 1.0), 2.0)   # 稀有矿
    LOG("[W1] assets done")


try:
    main()
except Exception:  # noqa: BLE001
    WARN("[W1] FAILED\n" + traceback.format_exc())
    raise
