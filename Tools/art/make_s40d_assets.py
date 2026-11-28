# -*- coding: utf-8 -*-
"""S40d 资产管线：材质实例 + 牌面 + 全息材质 + 三件 NASA 真实模型导入。

素材硬性规定（game/21）：表面材质只用 E:\ResourceLibrary\materials 里已下载的真实
PBR（ambientCG CC0 / Poly Haven CC0），UE 内挂 M_HD_Surface 母材质做 MI；模型只用
NASA 3D Resources（公有领域）/Poly Haven CC0。

导入前置（都已跑过）：
  * build/s40d/glb/saturn_v_static.glb   火箭（32 m 高，顶点已烘缩放，34,814 tri）
  * build/s40d/glb/mobile_launcher_static.glb 平台（去动画 + node.scale×2.44）
  * /Game/Art/Intro/Rocket/Gantry/SM_S40D_Gantry  塔架（724 件 GeometryScript 合并）
"""
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
MAT_SRC = r"E:\ResourceLibrary\materials"
GLB_DIR = os.path.join(PROJ, "build", "s40d", "glb")
SIGN_SRC = os.path.join(PROJ, "Tools", "art", "sources", "s40d")
MANIFEST = os.path.join(PROJ, "build", "s40d", "asset_manifest.json")

TEX = "/Game/S40d/Textures"
MAT = "/Game/S40d/Materials"
ROCKET = "/Game/Art/Intro/Rocket/Rocket"
LAUNCHER = "/Game/Art/Intro/Rocket/Launcher"
GANTRY_DIR = "/Game/Art/Intro/Rocket/Gantry"
GANTRY = "/Game/Art/Intro/Rocket/Gantry/SM_S40D_Gantry"
ROCKET_DEST = "/Game/Art/Intro/Rocket/Rocket"
LAUNCHER_DEST = "/Game/Art/Intro/Rocket/Launcher"
HALL = "/Game/Art/Intro/Hall"
ROCKET_ASSET = "/Game/Art/Intro/Rocket/SM_S40D_SaturnV"
LAUNCHER_ASSET = "/Game/Art/Intro/Rocket/SM_S40D_MobileLauncher"
HD_PARENT = "/Game/Realistic/Materials/HD/M_HD_Surface"
SIGN_PARENT = "/Game/S40b/Materials/M_S40B_Sign"

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
MAN = {"textures": [], "materials": [], "signs": [], "models": [], "cleanup": []}


def log(msg):
    unreal.log("S40D_ASSET %s" % msg)


def load(path):
    return eal.load_asset(path)


def save(asset):
    eal.save_asset(asset.get_path_name(), only_if_is_dirty=False)


def ensure_dir(path):
    if not eal.does_directory_exist(path):
        eal.make_directory(path)


# ---------------------------------------------------------------------------
# 贴图
# ---------------------------------------------------------------------------
def import_texture(name, filename, kind="color"):
    path = "%s/%s" % (TEX, name)
    if eal.does_asset_exist(path):
        return load(path)
    task = unreal.AssetImportTask()
    task.filename = filename
    task.destination_path = TEX
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = True
    tools.import_asset_tasks([task])
    tex = load(path)
    if tex is None:
        raise RuntimeError("texture import failed: %s" % filename)
    if kind == "normal":
        tex.set_editor_property("compression_settings",
                                unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("srgb", False)
    elif kind == "mask":
        tex.set_editor_property("compression_settings",
                                unreal.TextureCompressionSettings.TC_MASKS)
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
    save(tex)
    MAN["textures"].append({"name": name, "file": filename, "kind": kind})
    return tex


def acg_set(folder, stem):
    """ambientCG 2K JPG 套图 -> {T_BaseColor,T_Normal,T_ORM}"""
    base = os.path.join(MAT_SRC, folder)
    set_name = "%s %s" % (folder, stem)

    def f(suffix):
        return os.path.join(base, "%s_2K-JPG_%s.jpg" % (stem, suffix))

    color = import_texture("T_%s_Color" % stem, f("Color"), "color")
    normal = import_texture("T_%s_Normal" % stem, f("NormalGL"), "normal")
    rough = import_texture("T_%s_Rough" % stem, f("Roughness"), "mask")
    metal = import_texture("T_%s_Metal" % stem, f("Metalness"), "mask")
    ao_path = f("AmbientOcclusion")
    ao = import_texture("T_%s_AO" % stem, ao_path, "mask") if os.path.isfile(ao_path) else None
    MAN.setdefault("sets", {})[set_name] = {"folder": folder, "stem": stem}
    return {"T_BaseColor": color, "T_Normal": normal, "T_Rough": rough,
            "T_Metal": metal, "T_AO": ao}


def ph_set(folder):
    """Poly Haven 2K 套图。folder 形如 ph_concrete_panels_2k，套图文件名去掉 ph_/_2k。"""
    base = os.path.join(MAT_SRC, folder)
    stem = folder[3:] if folder.startswith("ph_") else folder
    stem = stem[:-3] if stem.endswith("_2k") else stem
    color = import_texture("T_%s_diff" % stem, os.path.join(base, "%s_diff_2k.jpg" % stem), "color")
    arm = import_texture("T_%s_arm" % stem, os.path.join(base, "%s_arm_2k.jpg" % stem), "mask")
    normal = import_texture("T_%s_nor" % stem, os.path.join(base, "%s_nor_gl_2k.jpg" % stem), "normal")
    MAN.setdefault("sets", {})["ph " + stem] = {"folder": folder, "stem": stem}
    return {"T_BaseColor": color, "T_Normal": normal, "T_ARM": arm}


# ---------------------------------------------------------------------------
# 材质实例
# ---------------------------------------------------------------------------
def build_hd(name, tex_set, ruff=1.0, metal=1.0, uv=1.0, tint=(1.0, 1.0, 1.0)):
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mi = tools.create_asset(name, MAT, unreal.MaterialInstanceConstant,
                            unreal.MaterialInstanceConstantFactoryNew())
    parent = load(HD_PARENT)
    if parent is None:
        raise RuntimeError("missing HD parent %s" % HD_PARENT)
    mi.set_editor_property("parent", parent)
    for key, tex in tex_set.items():
        if tex is None:
            continue
        if key == "T_ORM":
            continue
        lib.set_material_instance_texture_parameter_value(mi, key, tex)
    lib.set_material_instance_scalar_parameter_value(mi, "RoughnessMul", ruff)
    lib.set_material_instance_scalar_parameter_value(mi, "MetallicMul", metal)
    lib.set_material_instance_scalar_parameter_value(mi, "UVScale", uv)
    lib.set_material_instance_vector_parameter_value(mi, "Tint", unreal.LinearColor(*tint, 1.0))
    save(mi)
    MAN["materials"].append({"name": name, "path": path, "parent": HD_PARENT,
                             "uv_scale": uv, "roughness_mul": ruff, "metallic_mul": metal})
    return mi


def build_sign(name, tex_path, brightness=1.4):
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mi = tools.create_asset(name, MAT, unreal.MaterialInstanceConstant,
                            unreal.MaterialInstanceConstantFactoryNew())
    parent = load(SIGN_PARENT)
    if parent is None:
        raise RuntimeError("missing sign parent %s" % SIGN_PARENT)
    mi.set_editor_property("parent", parent)
    lib.set_material_instance_texture_parameter_value(mi, "SignTex", tex_path)
    lib.set_material_instance_scalar_parameter_value(mi, "Brightness", brightness)
    save(mi)
    MAN["signs"].append({"name": name, "path": path, "texture": tex_path.get_path_name()})
    return mi


def build_sky():
    """夜空材质：S40f 的全景星空贴图（Poly Haven 星野 HDRI 转出的 equirect）+ 亮度增益。

    直接复用 M_S40f_Stars 会太暗（它是给远景天空球用的、故意压了增益），
    这里用同一张真实贴图自建 unlit emissive 材质，把星点提亮到肉眼可见。
    """
    name = "M_S40D_Sky"
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", False)
    mat.set_editor_property("used_with_static_mesh", True)
    tex = load("/Game/Art/S40f/Textures/T_S40f_StarsSky")
    if tex is None:
        raise RuntimeError("missing stars texture")
    samp = lib.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, -800, 0)
    samp.set_editor_property("parameter_name", "StarsPano")
    samp.set_editor_property("texture", tex)
    gain = lib.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -800, 260)
    gain.set_editor_property("parameter_name", "SkyGain")
    gain.set_editor_property("default_value", 9.0)
    mul = lib.create_material_expression(mat, unreal.MaterialExpressionMultiply, -500, 60)
    lib.connect_material_expressions(samp, "RGB", mul, "A")
    lib.connect_material_expressions(gain, "", mul, "B")
    lib.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.recompile_material(mat)
    save(mat)
    MAN["materials"].append({"name": name, "path": path, "parent": None,
                             "note": "夜空：unlit emissive，采样 T_S40f_StarsSky（真实星野贴图）"})
    return mat


def build_hologram():
    name = "M_S40D_Hologram"
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ADDITIVE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("wireframe", True)
    fres = lib.create_material_expression(mat, unreal.MaterialExpressionFresnel, -700, -120)
    fres.set_editor_property("exponent", 2.0)
    fres.set_editor_property("base_reflect_fraction", 0.15)
    col = lib.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -700, 120)
    col.set_editor_property("parameter_name", "HoloColor")
    col.set_editor_property("default_value", unreal.LinearColor(0.05, 0.80, 1.0, 1.0))
    gain = lib.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -700, 320)
    gain.set_editor_property("parameter_name", "HoloGain")
    gain.set_editor_property("default_value", 3.0)
    mul_a = lib.create_material_expression(mat, unreal.MaterialExpressionMultiply, -420, 0)
    lib.connect_material_expressions(fres, "", mul_a, "A")
    lib.connect_material_expressions(col, "", mul_a, "B")
    mul_b = lib.create_material_expression(mat, unreal.MaterialExpressionMultiply, -200, 120)
    lib.connect_material_expressions(mul_a, "", mul_b, "A")
    lib.connect_material_expressions(gain, "", mul_b, "B")
    lib.connect_material_property(mul_b, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.recompile_material(mat)
    save(mat)
    MAN["materials"].append({"name": name, "path": path, "parent": None,
                             "note": "全息光效：Unlit+Additive+Wireframe，非表面纹理"})
    return mat


# ---------------------------------------------------------------------------
# 模型导入
# ---------------------------------------------------------------------------
def import_model(filename, dest_dir, dest_name, final_path=None, clean=True):
    if clean and eal.does_directory_exist(dest_dir):
        eal.delete_directory(dest_dir)
    ensure_dir(dest_dir)
    task = unreal.AssetImportTask()
    task.filename = filename
    task.destination_path = dest_dir
    task.destination_name = dest_name
    task.automated = True
    task.replace_existing = True
    task.save = True
    tools.import_asset_tasks([task])
    meshes = []
    for path in eal.list_assets(dest_dir, recursive=True, include_folder=False):
        asset = load(path)
        if isinstance(asset, unreal.StaticMesh):
            meshes.append(asset)
    if final_path and meshes:
        old = meshes[0].get_path_name()
        if old != final_path:
            eal.rename_asset(old, final_path)
        for stale in (ROCKET_DEST, LAUNCHER_DEST):
            if stale in final_path and eal.does_directory_exist(stale):
                eal.delete_directory(stale)
        meshes = [load(final_path)] if eal.does_asset_exist(final_path) else meshes
    return meshes


def finalize(mesh, slot_materials=None):
    """关 Nanite、可选换材质槽、存盘、返回统计。"""
    try:
        mesh.set_editor_property("nanite_settings",
                                 unreal.MeshNaniteSettings(enabled=False))
    except Exception as exc:  # noqa: BLE001
        log("nanite off failed on %s: %s" % (mesh.get_name(), exc))
    if slot_materials:
        slots = mesh.get_editor_property("static_materials")
        for index in range(len(slots)):
            mi = slot_materials[index % len(slot_materials)]
            entry = slots[index]
            entry.set_editor_property("material_interface", mi)
            slots[index] = entry
        mesh.set_editor_property("static_materials", slots)
    save(mesh)
    box = mesh.get_bounding_box()
    return {"name": mesh.get_name(), "path": mesh.get_path_name(),
            "tris": int(mesh.get_num_triangles(0)),
            "slots": len(mesh.get_editor_property("static_materials")),
            "size_cm": [round(box.max.x - box.min.x, 1),
                        round(box.max.y - box.min.y, 1),
                        round(box.max.z - box.min.z, 1)]}


def rocket_slots():
    """火箭按槽名分派材质：col_ 桶按亮度挑白漆/黑防热，tex_ 桶保留 NASA 原贴图。"""
    return None


def assign_rocket(mesh, white, dark):
    slots = mesh.get_editor_property("static_materials")
    for index in range(len(slots)):
        entry = slots[index]
        slot_name = str(entry.get_editor_property("material_slot_name"))
        if slot_name.startswith("col_"):
            try:
                rgb = [int(slot_name[4:][i:i + 2], 16) for i in (0, 2, 4)]
            except ValueError:
                rgb = [128, 128, 128]
            lum = sum(rgb) / 3.0 / 255.0
            entry.set_editor_property("material_interface", white if lum > 0.45 else dark)
            slots[index] = entry
    mesh.set_editor_property("static_materials", slots)


def main():
    for path in (TEX, MAT, ROCKET, LAUNCHER):
        ensure_dir(path)

    # 0) 清掉探针留下的临时资产
    for junk in ("/Game/S40d/_probe2", "/Game/S40d/_probe3"):
        if eal.does_directory_exist(junk):
            eal.delete_directory(junk)
            MAN["cleanup"].append(junk)
            log("deleted probe dir %s" % junk)

    # 1) 材质（全部真实 PBR 套图）
    concrete = acg_set("acg_Concrete042C_2K", "Concrete042C")
    painted = acg_set("acg_PaintedMetal016_2K", "PaintedMetal016")
    metal041 = acg_set("acg_Metal041B_2K", "Metal041B")
    metal032 = acg_set("acg_Metal032_2K", "Metal032")
    metal064 = acg_set("acg_Metal064_2K", "Metal064")
    corrugated = acg_set("acg_CorrugatedSteel009_2K", "CorrugatedSteel009")
    solar = acg_set("acg_SolarPanel003_2K", "SolarPanel003")
    panels = ph_set("ph_concrete_panels_2k")
    plate = ph_set("ph_metal_plate_2k")

    mi_floor = build_hd("MI_S40D_FloorConcrete", concrete, ruff=1.0, metal=1.0, uv=40.0)
    mi_wall = build_hd("MI_S40D_WallPaint", painted, ruff=0.9, metal=0.6, uv=18.0)
    mi_dark = build_hd("MI_S40D_MetalDark", metal041, ruff=0.85, metal=1.0, uv=14.0)
    mi_mid = build_hd("MI_S40D_MetalMid", metal032, ruff=0.9, metal=0.9, uv=12.0)
    mi_pipe = build_hd("MI_S40D_PipeMetal", metal064, ruff=0.8, metal=1.0, uv=10.0)
    mi_deck = build_hd("MI_S40D_Deck", corrugated, ruff=1.0, metal=0.8, uv=26.0)
    mi_screen = build_hd("MI_S40D_Screen", solar, ruff=1.2, metal=0.4, uv=4.0,
                         tint=(0.55, 0.95, 1.0))
    mi_panel = build_hd("MI_S40D_ConcretePanel", panels, ruff=1.0, metal=0.1, uv=12.0)
    mi_plate = build_hd("MI_S40D_MetalPlate", plate, ruff=0.95, metal=0.9, uv=12.0)

    # 2) 牌面（PIL 生成，挂 M_S40B_Sign）
    sign_jobs = [
        ("MI_S40D_CountdownA", "T_S40D_Countdown_10m.png", 1.5),
        ("MI_S40D_CountdownB", "T_S40D_Countdown_10s.png", 1.7),
        ("MI_S40D_Prompt", "T_S40D_Prompt.png", 1.6),
        ("MI_S40D_BaySign", "T_S40D_Bay.png", 1.5),
    ]
    for name, png, bright in sign_jobs:
        tex = import_texture("T_" + png[:-4], os.path.join(SIGN_SRC, png), "color")
        build_sign(name, tex, bright)

    # 3) 全息
    build_hologram()
    build_sky()
    # 夜空穹顶：直接复用 S40b 的发光牌材质（真实贴图 + Brightness 标量），
    # UV 走网格自身，正好对应天空球的等距圆柱映射。
    build_sign("MI_S40D_SkyDome", load("/Game/Art/S40f/Textures/T_S40f_StarsSky"), 30.0)
    MAN["signs"][-1]["note"] = "夜空穹顶：S40f 星野全景 (Poly Haven CC0 HDRI)"

    # 4) 大厅建筑构件（参数化 OBJ，1:1 cm，UV 已按 cm 展开）
    hall_jobs = [
        ("hall_floor", "MI_S40D_FloorConcrete"),
        ("hall_wall_lower", "MI_S40D_ConcretePanel"),
        ("hall_wall_upper", "MI_S40D_WallPaint"),
        ("hall_walkway", "MI_S40D_Deck"),
        ("petal", "MI_S40D_MetalDark"),
        # 夜空穹顶直接用 S40f 的全景星空母材质（equirect unlit），不派生 MI
        ("sky_dome", None),
    ]
    if eal.does_directory_exist(HALL):
        eal.delete_directory(HALL)
    MAN["hall"] = []
    for stem, mi_name in hall_jobs:
        src = os.path.join(HERE, "sources", "s40d", stem + ".obj")
        if not os.path.isfile(src):
            log("missing hall obj %s" % src)
            continue
        meshes = import_model(src, HALL, stem, clean=False)
        mi = load("%s/%s" % (MAT, mi_name)) if mi_name else load("/Game/Art/S40f/Materials/M_S40f_Stars")
        for mesh in meshes:
            MAN["hall"].append(finalize(mesh, [mi] if mi else None))
    # 4) 火箭
    if os.path.isfile(os.path.join(GLB_DIR, "saturn_v_static.glb")):
        meshes = import_model(os.path.join(GLB_DIR, "saturn_v_static.glb"),
                              ROCKET_DEST, "SM_S40D_SaturnV", ROCKET_ASSET)
        for mesh in meshes:
            assign_rocket(mesh, mi_wall, mi_dark)
            MAN["models"].append(finalize(mesh))
    # 5) 塔架（已由 merge_gantry_objs.py 合并）
    gantry = load(GANTRY)
    if gantry is not None:
        MAN["models"].append(finalize(gantry, [mi_dark, mi_mid]))
    # 6) 移动平台（保留 NASA 自带贴图，只把金属槽换成库材质）
    if os.path.isfile(os.path.join(GLB_DIR, "mobile_launcher_static.glb")):
        meshes = import_model(os.path.join(GLB_DIR, "mobile_launcher_static.glb"),
                              LAUNCHER_DEST, "SM_S40D_MobileLauncher", LAUNCHER_ASSET)
        for mesh in meshes:
            MAN["models"].append(finalize(mesh))

    with open(MANIFEST, "w", encoding="utf-8") as handle:
        json.dump(MAN, handle, indent=2, ensure_ascii=False)
    log("WROTE %s  materials=%d signs=%d models=%d"
        % (MANIFEST, len(MAN["materials"]), len(MAN["signs"]), len(MAN["models"])))


main()
