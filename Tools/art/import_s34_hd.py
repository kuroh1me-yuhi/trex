"""world - S34: import the 8K HD sets, build the shared HD master + material instances,
rebuild M_Ground with 8K terrain layers, and assign machines / POI ruins.

Only material assets, material assignments and import settings change - no game logic.

Textures (8K source from G:, 4K derivative from G:):
  /Game/Realistic/Materials/HD/Textures/T_HD_<Role>_<Color|Normal|ORM>        (8192)
  /Game/Realistic/Materials/HD/Textures/T_HD_<Role>_<Color|Normal|ORM>_4K     (4096)
Materials:
  /Game/Realistic/Materials/HD/M_HD_Surface          (shared master, triplanar; machines have no UVs)
  /Game/Realistic/Materials/HD/MI_HD_<Role>          (8K MI)
  /Game/Realistic/Materials/HD/MI_HD_<Role>_4K       (4K MI)
  /Game/Art/Materials/M_Ground                       rebuilt: 5 layers x (albedo/normal/ORM) = 15 samplers
  /Game/Art/Materials/M_Ground4K                     duplicate using the 4K layer textures

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=E:/gameset/Tools/art/import_s34_hd.py -unattended -nullrhi -nosplash -stdout
"""

import json
import os
import sys
import time
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
sys.path.insert(0, PROJECT_DIR + "/Tools/art")
import s34_hd_sets as hd  # noqa: E402

HD_TEX = "/Game/Realistic/Materials/HD/Textures"
HD_MAT = "/Game/Realistic/Materials/HD"
ART_MAT = "/Game/Art/Materials"
MANIFEST = PROJECT_DIR + "/Content/Realistic/Materials/HD/s34_hd_materials.txt"
REPORT = PROJECT_DIR + "/build/s34/import_s34.json"
T0 = time.time()
D = {"textures": [], "materials": [], "assignments": [], "terrain": {}, "errors": [], "ok": False}

# final runtime assignment (material assignment only - no code changes)
MACHINE_ASSIGN = [
    ("SM_Assembler", "Concrete"),
    ("SM_Crusher", "Plastic"),
    ("SM_Miner", "Plastic"),
    ("SM_Furnace", "Ceramic"),
    ("SM_Generator", "BrushedSteel"),
    ("SM_Refinery", "Rust"),
    ("SM_TrainLoader", "Asphalt"),
]
POI_ASSIGN = [
    ("modular_fort_01_wall_thin_straight_02", "Concrete"),
    ("modular_fort_01_wall_thick_straight_02", "Brick"),
    ("modular_fort_01_tower_round", "Concrete"),
]


def log(msg):
    print("S34 " + str(msg))


def fail(msg):
    D["errors"].append(str(msg))
    log("ERROR " + str(msg))


def mel():
    return unreal.MaterialEditingLibrary


def tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def setp(obj, name, value):
    try:
        obj.set_editor_property(name, value)
        return True
    except Exception as exc:  # noqa: BLE001
        log("PROP_WARN %s.%s: %r" % (obj.get_name(), name, exc))
        return False


def add(mat, cls, x, y):
    node = mel().create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create_material_expression failed: %s" % cls)
    return node


def connect(src, dst, dst_index=0, src_out=""):
    names = list(mel().get_material_expression_input_names(dst))
    if not names:
        raise RuntimeError("no inputs on %s" % dst.get_class().get_name())
    name = str(names[dst_index])
    if name in ("", "None"):
        name = ""
    if not mel().connect_material_expressions(src, src_out, dst, name):
        raise RuntimeError("connect failed %s -> %s.%s" % (src.get_name(), dst.get_name(), name))


def scalar(mat, name, value, x, y):
    node = add(mat, unreal.MaterialExpressionScalarParameter, x, y)
    setp(node, "parameter_name", name)
    setp(node, "default_value", float(value))
    return node


def vector(mat, name, color, x, y):
    node = add(mat, unreal.MaterialExpressionVectorParameter, x, y)
    setp(node, "parameter_name", name)
    setp(node, "default_value", color)
    return node


def const3(mat, r, g, b, x, y):
    node = add(mat, unreal.MaterialExpressionConstant3Vector, x, y)
    setp(node, "constant", unreal.LinearColor(r, g, b, 1.0))
    return node


def mask(mat, src, r=False, g=False, b=False, x=0, y=0):
    node = add(mat, unreal.MaterialExpressionComponentMask, x, y)
    setp(node, "r", r)
    setp(node, "g", g)
    setp(node, "b", b)
    connect(src, node, 0)
    return node


def mul(mat, a, b, x, y):
    node = add(mat, unreal.MaterialExpressionMultiply, x, y)
    connect(a, node, 0)
    connect(b, node, 1)
    return node


def addn(mat, a, b, x, y):
    node = add(mat, unreal.MaterialExpressionAdd, x, y)
    connect(a, node, 0)
    connect(b, node, 1)
    return node


def divide(mat, a, b, x, y):
    node = add(mat, unreal.MaterialExpressionDivide, x, y)
    connect(a, node, 0)
    connect(b, node, 1)
    return node


def absn(mat, a, x, y):
    node = add(mat, unreal.MaterialExpressionAbs, x, y)
    connect(a, node)
    return node


def dot(mat, a, b, x, y):
    node = add(mat, unreal.MaterialExpressionDotProduct, x, y)
    connect(a, node, 0)
    connect(b, node, 1)
    return node


def normalize(mat, a, x, y):
    node = add(mat, unreal.MaterialExpressionNormalize, x, y)
    connect(a, node)
    return node


def lerp(mat, a, b, alpha, x, y):
    node = add(mat, unreal.MaterialExpressionLinearInterpolate, x, y)
    connect(a, node, 0)
    connect(b, node, 1)
    connect(alpha, node, 2)
    return node


# ---------------------------------------------------------------------------
# textures
# ---------------------------------------------------------------------------
def import_tex(src, name, srgb, comp, flip=False):
    dest = HD_TEX + "/" + name
    tex = unreal.load_asset(dest)
    if tex is None:
        if not os.path.exists(src.replace("/", "\\")):
            fail("missing texture source " + src)
            return None
        task = unreal.AssetImportTask()
        setp(task, "filename", src)
        setp(task, "destination_path", HD_TEX)
        setp(task, "destination_name", name)
        setp(task, "automated", True)
        setp(task, "replace_existing", True)
        setp(task, "save", True)
        tools().import_asset_tasks([task])
        tex = unreal.load_asset(dest)
    if tex is None:
        fail("texture import failed " + src)
        return None
    setp(tex, "srgb", bool(srgb))
    setp(tex, "compression_settings", comp)
    setp(tex, "compression_no_alpha", True)
    setp(tex, "mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    setp(tex, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
    setp(tex, "filter", unreal.TextureFilter.TF_TRILINEAR)
    setp(tex, "flip_green_channel", bool(flip))
    setp(tex, "virtual_texture_streaming", False)
    setp(tex, "max_texture_size", 8192)
    unreal.EditorAssetLibrary.save_loaded_asset(tex)
    info = {
        "name": name, "path": dest, "source": src,
        "srgb": bool(srgb), "compression": str(comp),
        "lodGroup": "TEXTUREGROUP_WORLD", "mipGen": "TMGS_FROM_TEXTURE_GROUP",
        "virtualTexture": False, "flipGreen": bool(flip),
        "size": [int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())],
    }
    D["textures"].append(info)
    return tex


def color_4k_path(folder):
    return "%s/%s/4k/%s_color_4k.jpg" % (hd.HD_ROOT, folder, folder)


def normal_4k_path(folder):
    return "%s/%s/4k/%s_normal_4k.jpg" % (hd.HD_ROOT, folder, folder)


def orm_4k_path(folder):
    return "%s/%s/4k/%s_orm_4k.jpg" % (hd.HD_ROOT, folder, folder)


def import_set(entry):
    """Import the 8K + 4K color/normal/ORM textures; returns dict role -> textures."""
    src = hd.source_paths(entry)
    if entry["kind"] == "ambientcg":
        src["orm"] = "%s/%s/%s_arm_8k.png" % (hd.HD_ROOT, entry["folder"], entry["folder"])
    role = entry["role"]
    out = {}
    for key, srgb, comp in (("color", True, unreal.TextureCompressionSettings.TC_DEFAULT),
                            ("normal", False, unreal.TextureCompressionSettings.TC_NORMALMAP),
                            ("orm", False, unreal.TextureCompressionSettings.TC_MASKS)):
        suffix = {"color": "Color", "normal": "Normal", "orm": "ORM"}[key]
        tex8 = import_tex(src[key], "T_HD_%s_%s" % (role, suffix), srgb, comp, entry.get("flipNormal", False))
        path4 = {"color": color_4k_path(entry["folder"]),
                 "normal": normal_4k_path(entry["folder"]),
                 "orm": orm_4k_path(entry["folder"])}[key]
        tex4 = import_tex(path4, "T_HD_%s_%s_4K" % (role, suffix), srgb, comp, entry.get("flipNormal", False))
        out[key] = (tex8, tex4)
    return out


# ---------------------------------------------------------------------------
# shared HD master (triplanar - machine meshes are generated boxes without UVs)
# ---------------------------------------------------------------------------
def build_hd_master(default_tex):
    ensure_dir(HD_MAT)
    path = HD_MAT + "/M_HD_Surface"
    mat = unreal.load_asset(path)
    if mat is None:
        mat = tools().create_asset("M_HD_Surface", HD_MAT, unreal.Material,
                                   unreal.MaterialFactoryNew())
    if mat is None:
        fail("could not create M_HD_Surface")
        return None
    for expr in mel().get_material_expressions(mat):
        mel().delete_material_expression(mat, expr)

    wp = add(mat, unreal.MaterialExpressionWorldPosition, -2200, 300)
    vn = add(mat, unreal.MaterialExpressionVertexNormalWS, -2200, 700)
    uv_scale = scalar(mat, "UVScale", 1.0 / 250.0, -2200, -200)
    tint = vector(mat, "Tint", unreal.LinearColor(1.0, 1.0, 1.0, 1.0), -2200, -400)
    n_strength = scalar(mat, "NormalStrength", 1.0, -2200, -600)
    r_mul = scalar(mat, "RoughnessMul", 1.0, -2200, -760)
    m_mul = scalar(mat, "MetallicMul", 1.0, -2200, -920)
    ao_strength = scalar(mat, "AOStrength", 1.0, -2200, -1080)

    # triplanar weights = normalize(|N|^2)
    a = absn(mat, vn, -2000, 700)
    a2 = mul(mat, a, a, -1840, 700)
    ones = const3(mat, 1.0, 1.0, 1.0, -1840, 860)
    wsum = dot(mat, a2, ones, -1680, 780)
    weights = divide(mat, a2, wsum, -1520, 700)
    w_r = mask(mat, weights, r=True, x=-1360, y=560)
    w_g = mask(mat, weights, g=True, x=-1360, y=680)
    w_b = mask(mat, weights, b=True, x=-1360, y=800)

    uv_x = mul(mat, mask(mat, wp, g=True, b=True, x=-1840, y=200), uv_scale, -1680, 200)
    uv_y = mul(mat, mask(mat, wp, r=True, b=True, x=-1840, y=320), uv_scale, -1680, 320)
    uv_z = mul(mat, mask(mat, wp, r=True, g=True, x=-1840, y=440), uv_scale, -1680, 440)
    uvs = [uv_x, uv_y, uv_z]
    ws = [w_r, w_g, w_b]

    def sample_map(param, sampler, tex, y):
        nodes = []
        for i, uv in enumerate(uvs):
            node = add(mat, unreal.MaterialExpressionTextureSampleParameter2D, -1300, y + i * 160)
            setp(node, "parameter_name", param)
            setp(node, "sampler_type", sampler)
            setp(node, "texture", tex)
            connect(uv, node, 0)
            nodes.append(node)
        acc = mul(mat, nodes[0], ws[0], -1080, y)
        acc = addn(mat, acc, mul(mat, nodes[1], ws[1], -1080, y + 160), -900, y)
        acc = addn(mat, acc, mul(mat, nodes[2], ws[2], -1080, y + 320), -720, y)
        return acc

    color = sample_map("T_BaseColor", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                       default_tex["color"], 200)
    normal = sample_map("T_Normal", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                        default_tex["normal"], 800)
    orm = sample_map("T_ORM", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS,
                     default_tex["orm"], 1400)

    base = mul(mat, color, tint, -400, 200)
    nrm = normalize(mat, mul(mat, normal, n_strength, -400, 800), -240, 800)
    rough = mul(mat, mask(mat, orm, g=True, x=-400, y=1400), r_mul, -240, 1400)
    metal = mul(mat, mask(mat, orm, b=True, x=-400, y=1600), m_mul, -240, 1600)
    ao = mul(mat, mask(mat, orm, r=True, x=-400, y=1800), ao_strength, -240, 1800)

    mel().connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel().connect_material_property(nrm, "", unreal.MaterialProperty.MP_NORMAL)
    mel().connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel().connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
    mel().connect_material_property(ao, "", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)
    setp(mat, "used_with_static_mesh", True)
    setp(mat, "used_with_instanced_static_meshes", True)
    mel().layout_material_expressions(mat)
    mel().recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("M_HD_Surface built (9 samplers / triplanar)")
    return mat


def make_mi(name, parent, texset, entry, rough_mul=1.0, metal_mul=1.0, normal_strength=1.0,
            tint=(1.0, 1.0, 1.0)):
    path = HD_MAT + "/" + name
    mi = unreal.load_asset(path)
    if mi is None:
        mi = tools().create_asset(name, HD_MAT, unreal.MaterialInstanceConstant,
                                  unreal.MaterialInstanceConstantFactoryNew())
    if mi is None:
        fail("could not create " + name)
        return None
    mel().set_material_instance_parent(mi, parent)
    mel().set_material_instance_texture_parameter_value(mi, "T_BaseColor", texset["color"])
    mel().set_material_instance_texture_parameter_value(mi, "T_Normal", texset["normal"])
    mel().set_material_instance_texture_parameter_value(mi, "T_ORM", texset["orm"])
    mel().set_material_instance_scalar_parameter_value(mi, "UVScale", 1.0 / float(entry["uvCm"]))
    mel().set_material_instance_scalar_parameter_value(mi, "NormalStrength", normal_strength)
    mel().set_material_instance_scalar_parameter_value(mi, "RoughnessMul", rough_mul)
    mel().set_material_instance_scalar_parameter_value(mi, "MetallicMul", metal_mul)
    mel().set_material_instance_scalar_parameter_value(mi, "AOStrength", 1.0)
    mel().set_material_instance_vector_parameter_value(mi, "Tint",
                                                       unreal.LinearColor(tint[0], tint[1], tint[2], 1.0))
    unreal.EditorAssetLibrary.save_loaded_asset(mi)
    D["materials"].append({"name": name, "parent": parent.get_path_name(),
                           "uvCm": entry["uvCm"]})
    return mi


# ---------------------------------------------------------------------------
# terrain: 5 HD layers in M_Ground
# ---------------------------------------------------------------------------
TERRAIN_LAYERS = ("Grass", "Pebble", "Rock", "Sand", "Snow")


def build_ground(tex8_by_layer):
    ground = unreal.load_asset(ART_MAT + "/M_Ground")
    if ground is None:
        fail("M_Ground missing")
        return None
    for expr in mel().get_material_expressions(ground):
        mel().delete_material_expression(ground, expr)

    wp = add(ground, unreal.MaterialExpressionWorldPosition, -1700, 200)
    vc = add(ground, unreal.MaterialExpressionVertexColor, -1700, -400)
    vn = add(ground, unreal.MaterialExpressionVertexNormalWS, -1700, -800)

    layers = {}
    for index, layer in enumerate(TERRAIN_LAYERS):
        y = -1500 + index * 760
        uv = mul(ground, mask(ground, wp, r=True, g=True, x=-1450, y=y - 220),
                 scalar(ground, layer + "UVScale", 1.0 / 300.0, -1500, y - 260), -1280, y - 220)
        alb = add(ground, unreal.MaterialExpressionTextureSampleParameter2D, -1080, y)
        setp(alb, "parameter_name", "T_%s_Color" % layer)
        setp(alb, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        setp(alb, "texture", tex8_by_layer[layer]["color"])
        connect(uv, alb, 0)
        # SM5 sampler budget: 5 color + 4 normal + 4 ORM = 13 (S28 shipped 13).
        # Pebble is albedo-only and shares Rock's normal/roughness, exactly like the
        # S28 dirt layer shared the grass maps.
        if layer == "Pebble":
            layers[layer] = {"albedo": alb, "normal": None, "rough": None}
            continue
        nrm = add(ground, unreal.MaterialExpressionTextureSampleParameter2D, -1080, y + 200)
        setp(nrm, "parameter_name", "T_%s_Normal" % layer)
        setp(nrm, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        setp(nrm, "texture", tex8_by_layer[layer]["normal"])
        connect(uv, nrm, 0)
        orm = add(ground, unreal.MaterialExpressionTextureSampleParameter2D, -1080, y + 400)
        setp(orm, "parameter_name", "T_%s_ORM" % layer)
        setp(orm, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        setp(orm, "texture", tex8_by_layer[layer]["orm"])
        connect(uv, orm, 0)
        layers[layer] = {"albedo": alb, "normal": nrm,
                         "rough": mask(ground, orm, g=True, x=-880, y=y + 400)}

    vc_r = mask(ground, vc, r=True, x=-1450, y=-400)
    vc_g = mask(ground, vc, g=True, x=-1450, y=-300)
    vc_b = mask(ground, vc, b=True, x=-1450, y=-200)
    vn_z = mask(ground, vn, b=True, x=-1450, y=-800)
    wp_z = mask(ground, wp, b=True, x=-1450, y=-900)

    def add_(a, b, x, y):
        return addn(ground, a, b, x, y)

    def mulc(a, value, x, y):
        node = add(ground, unreal.MaterialExpressionMultiply, x, y)
        setp(node, "const_b", float(value))
        connect(a, node, 0)
        return node

    def sub_(a, b, x, y):
        node = add(ground, unreal.MaterialExpressionSubtract, x, y)
        connect(a, node, 0)
        connect(b, node, 1)
        return node

    def sat_(a, x, y):
        node = add(ground, unreal.MaterialExpressionSaturate, x, y)
        connect(a, node)
        return node

    def one_minus_(a, x, y):
        node = add(ground, unreal.MaterialExpressionOneMinus, x, y)
        connect(a, node)
        return node

    rock_base = sat_(one_minus_(add_(add_(vc_r, vc_g, -1300, -220), vc_b, -1180, -160), -1000, -160), -850, -160)
    slope = one_minus_(absn(ground, vn_z, -1300, -800), -1150, -800)
    slope_start = scalar(ground, "SlopeRockStart", 0.10, -1300, -620)
    slope_range = scalar(ground, "SlopeRockRange", 0.30, -1300, -680)
    slope_rock = sat_(divide(ground, sub_(slope, slope_start, -1000, -800), slope_range, -850, -800), -700, -800)

    grass_w = add_(vc_r, mulc(vc_b, 0.35, -1300, -400), -1150, -400)
    pebble_w = mulc(vc_b, 0.65, -1300, -340)
    sand_w = vc_g
    rock_w = rock_base
    non_rock = add_(add_(grass_w, pebble_w, -1000, -420), sand_w, -850, -420)
    keep = one_minus_(slope_rock, -700, -560)
    grass_w = mul(ground, grass_w, keep, -850, -400)
    pebble_w = mul(ground, pebble_w, keep, -850, -340)
    sand_w = mul(ground, sand_w, keep, -850, -280)
    rock_w = add_(rock_w, mul(ground, non_rock, slope_rock, -700, -500), -550, -500)
    pebble_w = add_(pebble_w, mul(ground, non_rock, slope_rock, -700, -580), -550, -580)

    snow_line = scalar(ground, "SnowLineCm", 5000.0, -1300, -1000)
    snow_fade = scalar(ground, "SnowFadeCm", 900.0, -1300, -1060)
    snow_h = sat_(divide(ground, sub_(wp_z, snow_line, -1000, -1000), snow_fade, -850, -1000), -700, -1000)
    snow_flat = sat_(divide(ground, sub_(vn_z, scalar(ground, "SnowSlopeMin", 0.60, -1300, -1200), -1000, -1200),
                            scalar(ground, "SnowSlopeRange", 0.35, -1300, -1260), -850, -1200), -700, -1200)
    sand_gate = sat_(one_minus_(mulc(sand_w, 0.85, -700, -300), -550, -300), -400, -300)
    snow_w = mul(ground, mul(ground, snow_h, snow_flat, -550, -1100), sand_gate, -400, -1100)

    total = add_(add_(add_(add_(grass_w, pebble_w, -550, -200), sand_w, -400, -200), rock_w, -250, -200), snow_w, -100, -200)
    inv_total = add(ground, unreal.MaterialExpressionDivide, 50, -200)
    setp(inv_total, "const_a", 1.0)
    connect(total, inv_total, 1)
    weights = {}
    for i, name in enumerate(TERRAIN_LAYERS):
        src = {"Grass": grass_w, "Pebble": pebble_w, "Rock": rock_w,
               "Sand": sand_w, "Snow": snow_w}[name]
        weights[name] = mul(ground, src, inv_total, 250, -300 + i * 120)

    color = None
    rough = None
    normal = None
    for i, name in enumerate(TERRAIN_LAYERS):
        cm = mul(ground, layers[name]["albedo"], weights[name], 700, -700 - i * 10)
        color = cm if color is None else add_(color, cm, 900, -700)
        rough_src = layers[name]["rough"] if layers[name]["rough"] is not None else layers["Rock"]["rough"]
        rm = mul(ground, rough_src, weights[name], 700, 100 + i * 10)
        rough = rm if rough is None else add_(rough, rm, 900, 100)
        normal_src = layers[name]["normal"] if layers[name]["normal"] is not None else layers["Rock"]["normal"]
        nm = mul(ground, normal_src, weights[name], 700, 500 + i * 10)
        normal = nm if normal is None else add_(normal, nm, 900, 500)

    normal_norm = normalize(ground, normal, 1100, 500)
    mel().connect_material_property(color, "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel().connect_material_property(normal_norm, "", unreal.MaterialProperty.MP_NORMAL)
    mel().connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    metal = add(ground, unreal.MaterialExpressionConstant, 1100, 700)
    setp(metal, "r", 0.0)
    mel().connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
    setp(ground, "used_with_static_mesh", True)
    setp(ground, "used_with_instanced_static_meshes", True)
    mel().layout_material_expressions(ground)
    mel().recompile_material(ground)
    unreal.EditorAssetLibrary.save_loaded_asset(ground)
    log("M_Ground rebuilt: 5 HD layers / 15 samplers")
    return ground


def set_params(inst, values):
    for key, value in values.items():
        if isinstance(value, unreal.LinearColor):
            mel().set_material_instance_vector_parameter_value(inst, key, value)
        else:
            mel().set_material_instance_scalar_parameter_value(inst, key, float(value))


def make_terrain_mi(name, parent, tex_by_layer):
    path = ART_MAT + "/" + name
    inst = unreal.load_asset(path)
    if inst is None:
        inst = tools().create_asset(name, ART_MAT, unreal.MaterialInstanceConstant,
                                    unreal.MaterialInstanceConstantFactoryNew())
    mel().set_material_instance_parent(inst, parent)
    for layer in TERRAIN_LAYERS:
        mel().set_material_instance_texture_parameter_value(inst, "T_%s_Color" % layer,
                                                             tex_by_layer[layer]["color"])
        if layer == "Pebble":
            continue  # albedo-only layer (shares Rock's normal/ORM)
        mel().set_material_instance_texture_parameter_value(inst, "T_%s_Normal" % layer,
                                                             tex_by_layer[layer]["normal"])
        mel().set_material_instance_texture_parameter_value(inst, "T_%s_ORM" % layer,
                                                             tex_by_layer[layer]["orm"])
    set_params(inst, {
        "GrassUVScale": 1.0 / 300.0, "PebbleUVScale": 1.0 / 350.0, "RockUVScale": 1.0 / 600.0,
        "SandUVScale": 1.0 / 350.0, "SnowUVScale": 1.0 / 700.0,
        "SnowLineCm": 5000.0, "SnowFadeCm": 800.0, "SnowSlopeMin": 0.10,
        "SnowSlopeRange": 0.35, "SlopeRockStart": 0.10, "SlopeRockRange": 0.30,
    })
    unreal.EditorAssetLibrary.save_loaded_asset(inst)
    D["materials"].append({"name": name, "parent": parent.get_path_name(), "uvCm": None})
    return inst


# ---------------------------------------------------------------------------
# mesh material assignment
# ---------------------------------------------------------------------------
def mesh_slots(mesh):
    try:
        return list(mesh.get_editor_property("static_materials"))
    except Exception:  # noqa: BLE001
        return []


def assign_mesh(mesh_path, mi, slot=0):
    mesh = unreal.load_asset(mesh_path)
    if mesh is None:
        fail("mesh missing " + mesh_path)
        return False
    slots = mesh_slots(mesh)
    if not slots:
        fail("mesh has no material slots " + mesh_path)
        return False
    ok = False
    try:
        sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
        ok = bool(sub.set_material(mesh, slot, mi))
    except Exception as exc:  # noqa: BLE001
        log("set_material subsystem failed (%r), falling back to static_materials" % (exc,))
        ok = False
    if not ok:
        try:
            item = slots[slot]
            item.set_editor_property("material_interface", mi)
            slots[slot] = item
            mesh.set_editor_property("static_materials", slots)
            ok = True
        except Exception as exc:  # noqa: BLE001
            fail("slot assignment failed %s: %r" % (mesh_path, exc))
            return False
    unreal.EditorAssetLibrary.save_loaded_asset(mesh)
    D["assignments"].append({"mesh": mesh_path, "slot": slot, "material": mi.get_path_name(),
                             "slotCount": len(slots),
                             "slotNames": [str(getattr(s, "material_slot_name", "")) for s in slots]})
    return True


# ---------------------------------------------------------------------------
def main():
    ensure_dir(HD_TEX)
    ensure_dir(HD_MAT)

    imported = {}
    for entry in hd.SETS:
        log("import set %s (%s)" % (entry["role"], entry["kind"]))
        imported[entry["role"]] = import_set(entry)
    if D["errors"]:
        fail("texture import errors - aborting before materials")
        return

    master = build_hd_master({
        "color": imported["Concrete"]["color"][0],
        "normal": imported["Concrete"]["normal"][0],
        "orm": imported["Concrete"]["orm"][0],
    })
    if master is None:
        return

    # machine / POI MIs: 8K and 4K
    for entry in hd.SETS:
        role = entry["role"]
        if role in TERRAIN_LAYERS:
            continue
        tex = imported[role]
        make_mi("MI_HD_%s" % role, master,
                {"color": tex["color"][0], "normal": tex["normal"][0], "orm": tex["orm"][0]}, entry)
        make_mi("MI_HD_%s_4K" % role, master,
                {"color": tex["color"][1], "normal": tex["normal"][1], "orm": tex["orm"][1]}, entry)

    tex8 = {layer: {"color": imported[layer]["color"][0], "normal": imported[layer]["normal"][0],
                    "orm": imported[layer]["orm"][0]} for layer in TERRAIN_LAYERS}
    ground = build_ground(tex8)
    if ground is None:
        return
    tex4 = {layer: {"color": imported[layer]["color"][1], "normal": imported[layer]["normal"][1],
                    "orm": imported[layer]["orm"][1]} for layer in TERRAIN_LAYERS}
    # one shared master (M_Ground) + MIs: MI_GroundTerrain is the one the game loads.
    terrain_res = os.environ.get("S34_TERRAIN_RES", "8k").lower()
    mi8 = make_terrain_mi("MI_GroundTerrain8K", ground, tex8)
    mi4 = make_terrain_mi("MI_GroundTerrain4K", ground, tex4)
    active_tex = tex4 if terrain_res == "4k" else tex8
    mi_active = make_terrain_mi("MI_GroundTerrain", ground, active_tex)
    D["terrain"] = {"master": ground.get_path_name() if ground else "",
                    "mi8k": mi8.get_path_name() if mi8 else "",
                    "mi4k": mi4.get_path_name() if mi4 else "",
                    "mi_active": mi_active.get_path_name() if mi_active else "",
                    "active": terrain_res}

    # final machine assignment (slot 0 body keeps the original trim/accent slots intact)
    for mesh_name, role in MACHINE_ASSIGN:
        mi = unreal.load_asset(HD_MAT + "/MI_HD_%s" % role)
        assign_mesh("/Game/Art/Machines/%s.%s" % (mesh_name, mesh_name), mi, 0)
    for mesh_name, role in POI_ASSIGN:
        mi = unreal.load_asset(HD_MAT + "/MI_HD_%s" % role)
        assign_mesh("/Game/Realistic/Env/S28/modular_fort_01/modular_fort_01_2k/StaticMeshes/%s.%s" % (mesh_name, mesh_name), mi, 0)

    # HDRI sky (4K) - imported as a long-lat cube; not wired to the S21 sky on purpose
    hdr = hd.HD_ROOT + "/hdri_env_sky_4k/HDR-鐜澶╃┖_4k.hdr"
    if os.path.exists(hdr):
        ensure_dir("/Game/Realistic/HDRI")
        task = unreal.AssetImportTask()
        setp(task, "filename", hdr)
        setp(task, "destination_path", "/Game/Realistic/HDRI")
        setp(task, "destination_name", "T_HDRI_EnvSky_4K")
        setp(task, "automated", True)
        setp(task, "replace_existing", True)
        setp(task, "save", True)
        tools().import_asset_tasks([task])
        cube = unreal.load_asset("/Game/Realistic/HDRI/T_HDRI_EnvSky_4K")
        if cube is not None:
            setp(cube, "srgb", False)
            setp(cube, "compression_settings", unreal.TextureCompressionSettings.TC_HDR)
            setp(cube, "max_texture_size", 4096)
            unreal.EditorAssetLibrary.save_loaded_asset(cube)
            D["hdri"] = {"asset": cube.get_path_name(), "class": cube.get_class().get_name()}
            log("HDRI imported: %s" % cube.get_class().get_name())
        else:
            fail("HDRI import failed")

    write_manifest(imported)
    D["ok"] = not D["errors"]
    log("S34_IMPORT_%s textures=%d materials=%d assignments=%d errors=%d"
        % ("OK" if D["ok"] else "FAIL", len(D["textures"]), len(D["materials"]),
           len(D["assignments"]), len(D["errors"])))


def vram_mb(size):
    # BC7/BC5 = 1 byte/px, full mip chain x 4/3
    return size * size * 4.0 / 3.0 / (1024.0 * 1024.0)


def write_manifest(imported):
    ensure_dir("/Game/Realistic/Materials/HD")
    rows = ["# S34 HD 鏉愯川娓呭崟锛堟潵婧?/ 璁稿彲 / 鍒嗚鲸鐜?/ 瀵煎叆鍚庢樉瀛樹及绠楋級", ""]
    rows.append("| Role | Set | Source | License | 8K tex | 4K tex | VRAM 8K (MB) | VRAM 4K (MB) | Assigned to |")
    rows.append("|---|---|---|---|---|---|---:|---:|---|")
    assign = {}
    for mesh, role in MACHINE_ASSIGN:
        assign.setdefault(role, []).append(mesh)
    for mesh, role in POI_ASSIGN:
        assign.setdefault(role, []).append("POI:" + mesh)
    by_role = {e["role"]: e for e in hd.SETS}
    for entry in hd.SETS:
        role = entry["role"]
        tex = imported.get(role, {})
        names8 = [tex[k][0].get_name() for k in ("color", "normal", "orm") if tex.get(k)]
        rows.append("| %s | %s | %s | %s | %s | %s | %.1f | %.1f | %s |" % (
            role, entry["folder"], entry["source"], entry["license"],
            "<br>".join(names8), "<br>".join(n + "_4K" for n in names8),
            vram_mb(entry["res"]) * len(names8), vram_mb(4096) * len(names8),
            ", ".join(assign.get(role, [])) or ("terrain layer" if role in TERRAIN_LAYERS else "-")))
    rows.append("")
    rows.append("VRAM estimate = BC7/BC5 1 B/px x full mip chain (4/3); 8K texture = 89.5 MB, 4K = 22.4 MB.")
    with open(MANIFEST, "w", encoding="utf-8") as fh:
        fh.write("\n".join(rows) + "\n")


try:
    main()
except Exception:
    D["errors"].append(traceback.format_exc())
    log("FATAL " + traceback.format_exc())
finally:
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=2, ensure_ascii=False)
    log("wrote %s" % REPORT)
    log("elapsed %.1fs" % (time.time() - T0))
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass
