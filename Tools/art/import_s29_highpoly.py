"""world - S29 high-poly environment import (UE 5.8 full editor python).

Replaces the S28 low-poly environment set with Poly Haven *high-poly* meshes:
  * 3 leafy broadleaf trees (1.60M / 2.09M / 2.06M tris)
  * 1 conifer pine (4.23M tris single variation, trimmed from the 17.18M 3-tree glTF)
  * 4 photoscanned boulders (64.8k / 89.6k / 109.1k tris + boulder_02, S29c backfill)
  * 3 clumps of ground cover: grass / flowering shrub / celandine (2.5k-156k tris)

Every asset keeps its native 4K PBR set (diffuse / normalGL / ARM). The leaf and
blade materials use Poly Haven's **dedicated alpha map** (shipped next to the glTF but
never referenced by it) as a real Opacity Mask - S28 had to fake it with a
max(R,G,B) brightness threshold because it only had 2K JPGs with no alpha.

Each mesh gets **4 LOD levels** (LOD0 100% -> LOD3 ~0.8%) with explicit screen sizes,
so HISM can switch a 4M-tri pine down to ~30k tris a few metres away.

Writes:
  Content/Realistic/s29_highpoly.txt   (read by the C++ scene content layer)
  build/s29/import_report.json

Run (full editor, not -run=pythonscript: LODs need StaticMeshEditorSubsystem):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/import_s29_highpoly.py ^
      -unattended -nullrhi -nosplash -stdout
"""
import json
import os
import sys
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC = "G:/ResourceLibrary"
S29_ENV = "/Game/Realistic/Env/S29"
MAT_ROOT = "/Game/Realistic/Materials/S29"
MAT_TEX = MAT_ROOT + "/Textures"
MANIFEST = PROJECT_DIR + "/Content/Realistic/s29_highpoly.txt"
REPORT = PROJECT_DIR + "/build/s29/import_report.json"

# key -> (source glTF relative to SRC, source page, license, package dir)
MODELS = {
    "island_tree_01": ("env_highpoly/ph_hp_island_tree_01/island_tree_01_4k.gltf",
                       "https://polyhaven.com/a/island_tree_01", "CC0",
                       "env_highpoly/ph_hp_island_tree_01"),
    "island_tree_03": ("env_highpoly/ph_hp_island_tree_03/island_tree_03_4k.gltf",
                       "https://polyhaven.com/a/island_tree_03", "CC0",
                       "env_highpoly/ph_hp_island_tree_03"),
    "tree_small_02": ("env_highpoly/ph_hp_tree_small_02/tree_small_02_4k.gltf",
                      "https://polyhaven.com/a/tree_small_02", "CC0",
                      "env_highpoly/ph_hp_tree_small_02"),
    # trimmed single-variation glTF (Tools/art/trim_pine_gltf.py) sharing the original .bin
    "pine_tree_01": ("env_highpoly/ph_hp_pine_tree_01/pine_tree_01_b_4k_s29.gltf",
                     "https://polyhaven.com/a/pine_tree_01", "CC0",
                     "env_highpoly/ph_hp_pine_tree_01"),
    "namaqualand_boulder_02": ("env_highpoly/ph_hp_boulder_02/namaqualand_boulder_02_4k.gltf",
                               "https://polyhaven.com/a/namaqualand_boulder_02", "CC0",
                               "env_highpoly/ph_hp_boulder_02"),
    "namaqualand_boulder_03": ("env_highpoly/ph_hp_boulder_03/namaqualand_boulder_03_4k.gltf",
                               "https://polyhaven.com/a/namaqualand_boulder_03", "CC0",
                               "env_highpoly/ph_hp_boulder_03"),
    "namaqualand_boulder_05": ("env_highpoly/ph_hp_boulder_05/namaqualand_boulder_05_4k.gltf",
                               "https://polyhaven.com/a/namaqualand_boulder_05", "CC0",
                               "env_highpoly/ph_hp_boulder_05"),
    "namaqualand_boulder_06": ("env_highpoly/ph_hp_boulder_06/namaqualand_boulder_06_4k.gltf",
                               "https://polyhaven.com/a/namaqualand_boulder_06", "CC0",
                               "env_highpoly/ph_hp_boulder_06"),
    "grass_medium_02": ("env_highpoly/ph_hp_grass_medium_02/grass_medium_02_4k.gltf",
                        "https://polyhaven.com/a/grass_medium_02", "CC0",
                        "env_highpoly/ph_hp_grass_medium_02"),
    "shrub_01": ("env_highpoly/ph_hp_shrub_01/shrub_01_4k.gltf",
                 "https://polyhaven.com/a/shrub_01", "CC0", "env_highpoly/ph_hp_shrub_01"),
    "celandine_01": ("env_highpoly/ph_hp_celandine_01/celandine_01_4k.gltf",
                     "https://polyhaven.com/a/celandine_01", "CC0", "env_highpoly/ph_hp_celandine_01"),
}

# kind | key | glTF mesh name | target size cm | axis | LOD percent chain | LOD screen sizes
CURATED = [
    ("TREE_HP1", "island_tree_01", "island_tree_01", 1100.0, "z",
     (1.0, 0.10, 0.030, 0.008), (1.0, 0.35, 0.12, 0.04)),
    ("TREE_HP2", "island_tree_03", "island_tree_03", 1200.0, "z",
     (1.0, 0.10, 0.030, 0.008), (1.0, 0.35, 0.12, 0.04)),
    ("TREE_HP3", "tree_small_02", "tree_small_02", 700.0, "z",
     (1.0, 0.10, 0.030, 0.008), (1.0, 0.35, 0.12, 0.04)),
    ("PINE_HP", "pine_tree_01", "pine_tree_01_b", 1400.0, "z",
     (1.0, 0.09, 0.025, 0.006), (1.0, 0.35, 0.12, 0.04)),
    ("ROCK_HP1", "namaqualand_boulder_03", "realCap_Model_2", 260.0, "max",
     (1.0, 0.45, 0.18, 0.06), (1.0, 0.5, 0.2, 0.07)),
    ("ROCK_HP2", "namaqualand_boulder_05", "Boulder", 320.0, "max",
     (1.0, 0.45, 0.18, 0.06), (1.0, 0.5, 0.2, 0.07)),
    ("ROCK_HP3", "namaqualand_boulder_06", "mesh_boulder_01_5m", 360.0, "max",
     (1.0, 0.45, 0.18, 0.06), (1.0, 0.5, 0.2, 0.07)),
    ("ROCK_HP4", "namaqualand_boulder_02", "boulder_02_5m", 300.0, "max",
     (1.0, 0.45, 0.18, 0.06), (1.0, 0.5, 0.2, 0.07)),
    ("GRASS_HP1", "grass_medium_02", "Plane.001", 95.0, "z",
     (1.0, 0.50, 0.20, 0.07), (1.0, 0.5, 0.2, 0.07), 4),
    ("GRASS_HP2", "grass_medium_02", "Plane.004", 110.0, "z",
     (1.0, 0.50, 0.20, 0.07), (1.0, 0.5, 0.2, 0.07), 0),
    ("SHRUB_HP", "shrub_01", "Circle.010", 150.0, "z",
     (1.0, 0.30, 0.10, 0.03), (1.0, 0.45, 0.16, 0.05)),
    ("FLOWER_HP", "celandine_01", "Plane.008", 80.0, "z",
     (1.0, 0.45, 0.18, 0.06), (1.0, 0.5, 0.2, 0.07)),
]

# 材质名 -> 判定为"叶片类"（Masked + 双面）的关键词。branches/dead_branches 是树皮，不是叶片。
FOLIAGE_KEYWORDS = ("leaves", "twig", "grass", "celandine", "shrub", "fern", "leaf")
# 树皮/岩石类应当被强制成两张面（Opaque + 单面）的关键词
BARK_KEYWORDS = ("bark", "branches", "trunk")

DATA = {"models": {}, "assets": [], "materials": [], "textures": [], "errors": []}


def log(msg):
    print("S29 " + msg)


def fail(msg):
    DATA["errors"].append(msg)
    log("ERROR " + msg)


def tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def mel():
    return unreal.MaterialEditingLibrary


def list_assets(path):
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=True, include_folder=False) or []))


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def folder_mb(path):
    total = 0
    for base, _dirs, files in os.walk(path.replace("/", "\\")):
        for name in files:
            try:
                total += os.path.getsize(os.path.join(base, name))
            except OSError:
                pass
    return round(total / (1024.0 * 1024.0), 2)


def import_task(filename, destination_path, destination_name):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", filename)
    task.set_editor_property("destination_path", destination_path)
    task.set_editor_property("destination_name", destination_name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    tools().import_asset_tasks([task])
    return task


def norm(text):
    return "".join(ch for ch in text.lower() if ch.isalnum())


def find_mesh(key, mesh_name, rank=0):
    """Interchange 有时用 glTF mesh 名、有时用 node 名（S28 见过两种），
    所以先精确匹配，再按名字归一化匹配，最后退回"按三角数排名第 rank 个"。"""
    candidates = []
    for path in list_assets("%s/%s" % (S29_ENV, key)):
        asset = unreal.load_asset(path)
        if isinstance(asset, unreal.StaticMesh):
            candidates.append(asset)

    for asset in candidates:
        if asset.get_name() == mesh_name:
            return asset
    for asset in candidates:
        if norm(asset.get_name()) == norm(mesh_name):
            return asset
    if not candidates:
        return None

    def tris(asset):
        return asset.get_num_triangles(0) if asset.get_num_lods() > 0 else 0

    candidates.sort(key=tris, reverse=True)
    if rank >= len(candidates):
        rank = 0
    picked = candidates[rank]
    log("mesh name fallback: wanted %s/%s, using %s (rank=%d of %d, %d tris)" % (
        key, mesh_name, picked.get_name(), rank, len(candidates), tris(picked)))
    return picked


def find_texture(name):
    path = MAT_TEX + "/" + name
    tex = unreal.load_asset(path + "." + name)
    return tex


def mi_textures(mi):
    found = {}
    try:
        for value in (mi.get_editor_property("texture_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            name = str(info.get_editor_property("name"))
            found[name] = value.get_editor_property("parameter_value")
    except Exception as exc:  # noqa: BLE001
        fail("mi textures %s: %r" % (mi.get_name(), exc))
    return found


def mi_scalars(mi):
    found = {}
    try:
        for value in (mi.get_editor_property("scalar_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            name = str(info.get_editor_property("name"))
            found[name] = float(value.get_editor_property("parameter_value"))
    except Exception as exc:  # noqa: BLE001
        fail("mi scalars %s: %r" % (mi.get_name(), exc))
    return found


def add_expr(mat, cls, x, y):
    node = mel().create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create_material_expression failed: %s" % cls)
    return node


def mask(mat, src, r=False, g=False, b=False, a=False, x=0, y=0):
    node = add_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", r)
    node.set_editor_property("g", g)
    node.set_editor_property("b", b)
    node.set_editor_property("a", a)
    # ComponentMask 的输入引脚在 UE 5.8 里叫 "None"（S28 踩过）
    input_name = str(mel().get_material_expression_input_names(node)[0])
    if not mel().connect_material_expressions(src, "", node, input_name):
        raise RuntimeError("mask connect failed: %s -> %s.%s" % (src.get_name(), node.get_name(), input_name))
    return node


def mul_const(mat, src, value, x, y):
    node = add_expr(mat, unreal.MaterialExpressionMultiply, x, y)
    node.set_editor_property("const_b", float(value))
    mel().connect_material_expressions(src, "", node, "A")
    return node


def alpha_for(material_name, key, src_dir):
    """Poly Haven 把叶片 alpha 单独出一张 <...>_alpha_4k.jpg，glTF 里不引用。"""
    candidates = []
    base = material_name
    if base.startswith(key):
        base = base[len(key):].lstrip("_")
    if base:
        candidates.append("%s_%s_alpha_4k" % (key, base))
    candidates.append("%s_alpha_4k" % key)
    candidates.append(key.split("_")[0] + "_alpha_4k")
    for stem in candidates:
        for sub in ("", "textures"):
            path = os.path.join(src_dir.replace("/", os.sep), sub, stem + ".jpg")
            if os.path.exists(path):
                return path, stem
    return None, None


def import_alpha(path, name):
    if find_texture(name) is not None:
        return find_texture(name)
    ensure_dir(MAT_TEX)
    import_task(path, MAT_TEX, name)
    tex = find_texture(name)
    if tex is None:
        fail("alpha texture import failed: %s" % name)
        return None
    try:
        # alpha 是遮罩不是颜色：关掉 sRGB，让采样值等于原始灰度（0.33 阈值才有意义）
        tex.set_editor_property("srgb", False)
        unreal.EditorAssetLibrary.save_loaded_asset(tex)
        log("alpha texture %s srgb=0" % name)
    except Exception as exc:  # noqa: BLE001
        log("alpha texture settings %s: %r (keeping sRGB)" % (name, exc))
    DATA["textures"].append({"name": name, "path": tex.get_path_name()})
    return tex


def material_ready(mat, foliage):
    """True = 这份材质已经完整，二次运行必须复用它而不是清空重建。"""
    params = {}
    for expr in mel().get_material_expressions(mat):
        if isinstance(expr, unreal.MaterialExpressionTextureSampleParameter2D):
            params[str(expr.get_editor_property("parameter_name"))] = expr.get_editor_property("texture")
    if params.get("BaseColorTexture") is None:
        return False
    if foliage and params.get("OpacityTexture") is None:
        return False
    return True


def env_mic_map(key):
    """Env 包里的 glTF 源材质（MIC，带 texture_parameter_values）。

    S29 中止的根因之一：第二次运行时机位槽已经指向脚本自己生成的 Material（没有
    texture_parameter_values），于是 make_material 造出 M_S29_M_S29_* 空壳、alpha 也没接。
    现在永远从 Env 包的源 MIC 取纹理，脚本可以反复跑。
    """
    found = {}
    for path in list_assets("%s/%s" % (S29_ENV, key)):
        if "/Materials/" not in path:
            continue
        asset = unreal.load_asset(path)
        if isinstance(asset, unreal.MaterialInstanceConstant):
            found[norm(asset.get_name())] = asset
    return found


def source_mic(slot_material_name, mic_map):
    base = slot_material_name
    while base.startswith("M_S29_"):
        base = base[len("M_S29_"):]
    return mic_map.get(norm(base))


def make_material(mi, foliage, alpha_tex, alpha_stem):
    name = "M_S29_" + mi.get_name()
    path = MAT_ROOT + "/" + name
    mat = unreal.load_asset(path)
    if mat is not None and material_ready(mat, foliage):
        log("material reuse %s foliage=%d alpha=%s" % (name, 1 if foliage else 0, alpha_stem or "-"))
        DATA["materials"].append({"name": name, "foliage": foliage, "alpha": alpha_stem,
                                  "path": mat.get_path_name(), "reused": True})
        return mat
    if mat is not None:
        for expr in mel().get_material_expressions(mat):
            mel().delete_material_expression(mat, expr)
    else:
        mat = tools().create_asset(name, MAT_ROOT, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        fail("could not create material " + path)
        return None

    textures = mi_textures(mi)
    base_tex = textures.get("BaseColorTexture")
    normal_tex = textures.get("NormalTexture")
    rough_tex = textures.get("MetallicRoughnessTexture")
    scalars = mi_scalars(mi)

    if base_tex is not None:
        base = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 0)
        base.set_editor_property("parameter_name", "BaseColorTexture")
        base.set_editor_property("texture", base_tex)
        mel().connect_material_property(base, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)
        if foliage:
            opacity = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 220)
            opacity.set_editor_property("parameter_name", "OpacityTexture")
            opacity.set_editor_property("texture", alpha_tex if alpha_tex is not None else base_tex)
            mel().connect_material_property(opacity, "R", unreal.MaterialProperty.MP_OPACITY_MASK)
    else:
        fail("no BaseColorTexture on " + mi.get_name())

    if normal_tex is not None:
        nrm = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, -260)
        nrm.set_editor_property("parameter_name", "NormalTexture")
        nrm.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        nrm.set_editor_property("texture", normal_tex)
        mel().connect_material_property(nrm, "RGB", unreal.MaterialProperty.MP_NORMAL)

    if rough_tex is not None:
        rough = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 520)
        rough.set_editor_property("parameter_name", "MetallicRoughnessTexture")
        rough.set_editor_property("texture", rough_tex)
        rough_g = mask(mat, rough, g=True, x=-650, y=520)
        rough_scale = scalars.get("RoughnessFactor", 1.0)
        if abs(rough_scale - 1.0) > 0.01:
            rough_g = mul_const(mat, rough_g, rough_scale, -480, 520)
        mel().connect_material_property(rough_g, "", unreal.MaterialProperty.MP_ROUGHNESS)

        metal = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 760)
        metal.set_editor_property("parameter_name", "MetallicTexture")
        metal.set_editor_property("texture", rough_tex)
        metal_b = mask(mat, metal, b=True, x=-650, y=760)
        metal_scale = scalars.get("MetallicFactor", 1.0)
        if abs(metal_scale - 1.0) > 0.01:
            metal_b = mul_const(mat, metal_b, metal_scale, -480, 760)
        mel().connect_material_property(metal_b, "", unreal.MaterialProperty.MP_METALLIC)
    else:
        zero = add_expr(mat, unreal.MaterialExpressionConstant, -650, 760)
        zero.set_editor_property("r", 0.0)
        mel().connect_material_property(zero, "", unreal.MaterialProperty.MP_METALLIC)

    try:
        mat.set_editor_property("blend_mode",
                                unreal.BlendMode.BLEND_MASKED if foliage else unreal.BlendMode.BLEND_OPAQUE)
        mat.set_editor_property("two_sided", bool(foliage))
        mat.set_editor_property("opacity_mask_clip_value", 0.33)
        mat.set_editor_property("used_with_static_mesh", True)
        mat.set_editor_property("used_with_instanced_static_meshes", True)
    except Exception as exc:  # noqa: BLE001
        fail("material flags %s: %r" % (name, exc))

    mel().layout_material_expressions(mat)
    if not mel().recompile_material(mat):
        log("recompile warning " + name)  # headless 假阴性（S21/S28 先例）
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    DATA["materials"].append({"name": name, "foliage": foliage, "alpha": alpha_stem,
                              "path": mat.get_path_name()})
    log("material %s foliage=%d alpha=%s base=%s" % (name, 1 if foliage else 0, alpha_stem or "-",
                                                     base_tex.get_name() if base_tex else "-"))
    return mat


def assign_material(mesh, index, material):
    try:
        mesh.set_material(index, material)
        return True
    except Exception as exc:  # noqa: BLE001
        fail("set_material %s[%d]: %r" % (mesh.get_name(), index, exc))
    try:
        mats = list(mesh.get_editor_property("static_materials"))
        mats[index].set_editor_property("material_interface", material)
        mesh.set_editor_property("static_materials", mats)
        return True
    except Exception as exc:  # noqa: BLE001
        fail("static_materials %s[%d]: %r" % (mesh.get_name(), index, exc))
    return False


def disable_nanite(mesh):
    """UE 5.8 的 glTF 导入默认把 StaticMesh 建成 Nanite。

    本项目 S10.1 起就有 `r.Nanite.ProjectEnabled=False` 的渲染策略，于是运行时只画
    Nanite 的 **fallback mesh**（1–3k 三角，GetNumTriangles 也只报这个数）——
    第一次 S29 导入就是这样：pine 4.23M → 1,895 三角。
    S29 的验收要求"高模必须生成 LOD（至少 3 级）+ HISM"，所以这里显式关掉 Nanite，
    让 LOD0 回到源网格（shrub 实测 1,820 → 156,012），再生成 4 级 LOD。
    """
    try:
        settings = mesh.get_editor_property("nanite_settings")
        if not settings.get_editor_property("enabled"):
            return False
        settings.set_editor_property("enabled", False)
        mesh.set_editor_property("nanite_settings", settings)
        log("nanite off %s" % mesh.get_name())
        return True
    except Exception as exc:  # noqa: BLE001
        fail("nanite off %s: %r" % (mesh.get_name(), exc))
        return False


def add_lods(mesh, percents, screens):
    def apply(pct, scr):
        settings = []
        for percent, screen in zip(pct, scr):
            s = unreal.StaticMeshReductionSettings()
            s.set_editor_property("percent_triangles", float(percent))
            s.set_editor_property("screen_size", float(screen))
            settings.append(s)
        options = unreal.StaticMeshReductionOptions()
        options.set_editor_property("auto_compute_lod_screen_size", False)
        options.set_editor_property("reduction_settings", settings)
        subsystem = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
        before = mesh.get_num_lods()
        result = subsystem.set_lods_with_notification(mesh, options, True)
        after = mesh.get_num_lods()
        log("lod %s %d->%d (ret=%d, asked=%d)" % (mesh.get_name(), before, after, result, len(pct)))
        return after

    after = apply(percents, screens)
    if after < 3 and len(percents) > 3:
        # 某些 5.8 版本对数组长度敏感：退回 3 级再试一次
        log("retry %s with 3 LODs" % mesh.get_name())
        after = apply(percents[:3], screens[:3])
    tris = [mesh.get_num_triangles(i) for i in range(after)]
    if after < 3:
        fail("lod %s only %d levels (need >=3)" % (mesh.get_name(), after))
    return after, tris


def cli_options():
    """--stage import|build|all  --keys a,b,c  --wipe（也读同名环境变量）

    S29 的网格太大（pine 单株 4.23M 三角、树 1.6–2.1M），全部挤在一个编辑器进程里
    会撞到系统提交上限（第一次尝试就在 pine 上 OOM 崩了：AvailableVirtual 0.09 GiB）。
    所以脚本按"导入 / 建材质+LOD"两段跑，并且可以用 --keys 分块，manifest 跨次合并。
    UE 的 -ExecutePythonScript 不接受参数，所以分块靠 build/run-s29-import-stages.bat
    设 S29_STAGE / S29_KEYS 环境变量传进来。
    """
    stage = os.environ.get("S29_STAGE", "all") or "all"
    keys = None
    wipe = os.environ.get("S29_WIPE", "") not in ("", "0")
    env_keys = os.environ.get("S29_KEYS", "")
    if env_keys.strip():
        keys = [item.strip() for item in env_keys.split(",") if item.strip()]
    args = sys.argv[1:]
    for index, arg in enumerate(args):
        if arg == "--stage" and index + 1 < len(args):
            stage = args[index + 1]
        elif arg.startswith("--stage="):
            stage = arg.split("=", 1)[1]
        elif arg == "--keys" and index + 1 < len(args):
            keys = [item.strip() for item in args[index + 1].split(",") if item.strip()]
        elif arg.startswith("--keys="):
            keys = [item.strip() for item in arg.split("=", 1)[1].split(",") if item.strip()]
        elif arg == "--wipe":
            wipe = True
    return stage, keys, wipe


def imported_meshes(key):
    return [path for path in list_assets("%s/%s" % (S29_ENV, key)) if "/StaticMeshes/" in path]


def merge_manifest(new_rows):
    """kind -> 行；保留之前分块跑出来的行，按 CURATED 顺序输出。"""
    rows = {}
    if os.path.exists(MANIFEST):
        with open(MANIFEST, "r", encoding="utf-8") as handle:
            for raw in handle:
                line = raw.strip()
                if not line or line.startswith("#"):
                    continue
                kind = line.split("|", 1)[0]
                rows[kind] = line
    rows.update(new_rows)
    order = [entry[0] for entry in CURATED]
    lines = [
        "# S29 high-poly environment assets (generated by Tools/art/import_s29_highpoly.py)",
        "# kind|key|asset|base_scale|z_offset_cm|target_cm|tris(lod0..3)|lods|material|source_url|license|package_mb|lod_screens",
    ]
    for kind in order:
        if kind in rows:
            lines.append(rows[kind])
    for kind in sorted(set(rows) - set(order)):
        lines.append(rows[kind])
    os.makedirs(os.path.dirname(MANIFEST), exist_ok=True)
    with open(MANIFEST, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")
    return len(lines) - 2


def main():
    stage, keys, wipe = cli_options()
    log("project=%s stage=%s keys=%s wipe=%d" % (PROJECT_DIR, stage, keys or "ALL", 1 if wipe else 0))
    if keys is not None:
        unknown = [key for key in keys if key not in MODELS]
        if unknown:
            fail("unknown keys %s" % unknown)
            keys = [key for key in keys if key in MODELS]

    ensure_dir("/Game/Realistic/Env")
    ensure_dir("/Game/Realistic/Materials")
    # 只清 S29 自己的两个目录，绝不动 S28/S20.1 的资产
    if wipe:
        for root in (S29_ENV, MAT_ROOT):
            for asset_path in list_assets(root):
                try:
                    unreal.EditorAssetLibrary.delete_asset(asset_path)
                except Exception as exc:  # noqa: BLE001
                    log("wipe skip %s: %r" % (asset_path, exc))
        if os.path.exists(MANIFEST):
            os.remove(MANIFEST)
    ensure_dir(S29_ENV)
    ensure_dir(MAT_ROOT)
    ensure_dir(MAT_TEX)

    for key, (rel, _url, _license, pkg_dir) in MODELS.items():
        DATA["models"][key] = {
            "source": SRC + "/" + rel,
            "source_mb": folder_mb(SRC + "/" + pkg_dir),
            "license": _license,
            "url": _url,
        }

    if stage in ("all", "import"):
        for key, (rel, _url, _license, _pkg_dir) in MODELS.items():
            if keys is not None and key not in keys:
                continue
            if imported_meshes(key):
                log("already imported, skip %s" % key)
                continue
            source = SRC + "/" + rel
            if not os.path.exists(source.replace("/", "\\")):
                fail("missing source " + source)
                continue
            import_task(source, S29_ENV + "/" + key, key)
            log("imported %s (%d meshes)" % (key, len(imported_meshes(key))))
            unreal.SystemLibrary.collect_garbage()
            ensure_dir(S29_ENV)
            ensure_dir(MAT_TEX)

    if stage in ("all", "build"):
        new_rows = {}
        for entry in CURATED:
            kind, key, mesh_name, target_cm, axis, percents, screens = entry[:7]
            rank = entry[7] if len(entry) > 7 else 0
            if keys is not None and key not in keys:
                continue
            mesh = find_mesh(key, mesh_name, rank)
            if mesh is None:
                fail("mesh not found: %s/%s (stage import 还没跑？)" % (key, mesh_name))
                continue
            src_dir = SRC + "/" + MODELS[key][3]
            # 必须先关 Nanite：否则 LOD0 只是 fallback mesh（见 disable_nanite 注释）。
            had_nanite = disable_nanite(mesh)
            mic_map = env_mic_map(key)
            mats = list(mesh.get_editor_property("static_materials"))
            material_paths = []
            for index, sm in enumerate(mats):
                mi = sm.get_editor_property("material_interface")
                if mi is None:
                    continue
                source = source_mic(mi.get_name(), mic_map)
                if source is None:
                    fail("no glTF source material for slot %s[%d] (%s)" % (mesh.get_name(), index, key))
                    continue
                mi_name = source.get_name().lower()
                foliage = any(word in mi_name for word in FOLIAGE_KEYWORDS) and not any(
                    word in mi_name for word in BARK_KEYWORDS)
                alpha_path, alpha_stem = (None, None)
                alpha_tex = None
                if foliage:
                    alpha_path, alpha_stem = alpha_for(source.get_name(), key, src_dir)
                    if alpha_path is None:
                        fail("no alpha map for foliage material %s (%s)" % (source.get_name(), key))
                    else:
                        alpha_tex = import_alpha(alpha_path, alpha_stem)
                log("slot %s[%d] mi=%s foliage=%d" % (mesh.get_name(), index, source.get_name(),
                                                      1 if foliage else 0))
                mat = make_material(source, foliage, alpha_tex, alpha_stem)
                if mat is not None:
                    assign_material(mesh, index, mat)
                    material_paths.append(mat.get_path_name())

            # LOD：Nanite 刚关掉的网格，现有 LOD 是基于 fallback 算的，必须重建。
            # 已经重建过的（Nanite 本来就是关的、且 >=3 级）直接复用，避免再花 1-2 分钟降面。
            lods = mesh.get_num_lods()
            tris = [mesh.get_num_triangles(i) for i in range(lods)]
            force_relod = os.environ.get("S29_RELOD", "") not in ("", "0")
            if had_nanite or lods < 3 or force_relod:
                lods, tris = add_lods(mesh, percents, screens)
            else:
                log("lod reuse %s lods=%d tris=%s" % (mesh.get_name(), lods, tris))
            # LOD 生成会触发重建：这里读到的包围盒才是源网格（非 Nanite fallback）的尺寸。
            box = mesh.get_bounding_box()
            size = [box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z]
            native = size[2] if axis == "z" else max(size)
            if native <= 1.0:
                fail("degenerate bounds %s %.3f" % (mesh_name, native))
                continue
            base_scale = target_cm / native
            z_offset = -box.min.z * base_scale
            unreal.EditorAssetLibrary.save_loaded_asset(mesh)
            info = DATA["models"].get(key, {})
            new_rows[kind] = "|".join(str(v) for v in [
                kind, key, mesh.get_path_name(), "%.5f" % base_scale, "%.3f" % z_offset,
                "%.1f" % target_cm, ",".join(str(t) for t in tris), lods, ",".join(material_paths),
                info.get("url", ""), info.get("license", "CC0"), "%.2f" % info.get("source_mb", 0.0),
                ",".join("%.3f" % s for s in screens),
            ])
            DATA["assets"].append({
                "kind": kind, "key": key, "mesh": mesh.get_path_name(), "base_scale": base_scale,
                "z_offset_cm": z_offset, "target_cm": target_cm, "native_cm": native,
                "tris": tris, "lods": lods, "materials": material_paths,
                "source_url": info.get("url", ""), "license": info.get("license", "CC0"),
                "source_mb": info.get("source_mb", 0.0),
            })
            log("curated %s %s scale=%.4f z=%.1f tris=%s" % (kind, mesh.get_name(), base_scale,
                                                             z_offset, tris))
            unreal.SystemLibrary.collect_garbage()

        # 清掉中止时留下的 M_S29_M_S29_* 空壳（槽位已全部改成 M_S29_*）。
        stale = 0
        for asset_path in list_assets(MAT_ROOT):
            if "/M_S29_M_S29_" in asset_path:
                try:
                    unreal.EditorAssetLibrary.delete_asset(asset_path)
                    stale += 1
                except Exception as exc:  # noqa: BLE001
                    log("stale material skip %s: %r" % (asset_path, exc))
        if stale:
            log("deleted %d stale M_S29_M_S29_* materials" % stale)

        rows = merge_manifest(new_rows)
        log("manifest %s (%d rows, this run added/updated %d)" % (MANIFEST, rows, len(new_rows)))

    # 每个叶片材质都必须真的连上 alpha，否则就是回到 S28 的"实心树叶"
    for entry in DATA["materials"]:
        if entry["foliage"] and not entry["alpha"]:
            fail("foliage material without alpha: %s" % entry["name"])

    expected = [entry for entry in CURATED if keys is None or entry[1] in keys]
    DATA["ok"] = len(DATA["errors"]) == 0
    if stage in ("all", "build"):
        DATA["ok"] = DATA["ok"] and len(DATA["assets"]) == len(expected)
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2, ensure_ascii=False)
    log("S29IMPORT_OK" if DATA["ok"] else "S29IMPORT_FAIL errors=%d" % len(DATA["errors"]))
    unreal.SystemLibrary.quit_editor()


try:
    main()
except Exception:  # noqa: BLE001
    fail("fatal\n" + traceback.format_exc())
    DATA["ok"] = False
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2, ensure_ascii=False)
    log("S29IMPORT_FAIL " + traceback.format_exc())
    unreal.SystemLibrary.quit_editor()
