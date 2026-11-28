# S13.3 - M_Pipe / MI_Pipe: flowing pipe material (UV scrolling stripes + emissive).
#
# The S13.3 pipe renderer draws one cylinder segment per pipe tile and a small joint/pump
# instance; item meshes are gone. Flow is expressed by a scrolling emissive stripe:
#   UV.x            = along the cylinder (pipe length)
#   FlowSpeed       = stripes / second (material scalar parameter, default 1.5)
#   FlowIntensity   = 0.28 (empty pipe) .. 1.0 (items in the network), set per sync by
#                     AFactoryWorldView::ResolvePipeMaterial / SyncEntities
#   FlowColor       = emissive tint (cyan for pipes, amber for pumps)
# The material is lit (DefaultLit) so the dark metal base still reads under the sun.
#
# Run:
#   UnrealEditor-Cmd.exe E:\gameset\World.uproject -run=pythonscript
#       -script=E:\gameset\Tools\art\make_pipe_material.py -unattended -nullrhi -nosplash
import unreal

MAT = "/Game/Art/Materials"
lib = unreal.MaterialEditingLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()


def save(asset):
    path = asset.get_path_name().split(".")[0]
    unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
    print("S13_3_SAVED %s" % path)


def create_expr(mat, cls, x, y):
    e = lib.create_material_expression(mat, cls, x, y)
    if e is None:
        raise RuntimeError("create_material_expression failed for %s" % cls)
    return e


def input_name(expr, index=0):
    names = lib.get_material_expression_input_names(expr)
    if not names:
        raise RuntimeError("no inputs on %s" % expr.get_class().get_name())
    return str(names[index])


def connect(src, dst, dst_index=0, src_out=""):
    name = input_name(dst, dst_index)
    if not lib.connect_material_expressions(src, src_out, dst, name):
        raise RuntimeError("connect failed: %s -> %s.%s" % (src.get_name(), dst.get_name(), name))


def set_prop(expr, prop, value):
    try:
        expr.set_editor_property(prop, value)
    except Exception as exc:  # noqa: BLE001
        print("S13_3_PROP_WARN %s.%s: %s" % (expr.get_class().get_name(), prop, exc))


def scalar(mat, name, value, x, y):
    e = create_expr(mat, unreal.MaterialExpressionScalarParameter, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "default_value", float(value))
    return e


def vector(mat, name, color, x, y):
    e = create_expr(mat, unreal.MaterialExpressionVectorParameter, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "default_value", color)
    return e


# ---------------------------------------------------------------- M_Pipe graph
pipe = None
try:
    if unreal.EditorAssetLibrary.does_asset_exist("%s/M_Pipe" % MAT):
        pipe = unreal.EditorAssetLibrary.load_asset("%s/M_Pipe" % MAT)
        lib.delete_all_material_expressions(pipe)
        print("S13_3_INFO M_Pipe existed, graph cleared")
    else:
        pipe = tools.create_asset("M_Pipe", MAT, unreal.Material, unreal.MaterialFactoryNew())
        print("S13_3_INFO M_Pipe created")
    set_prop(pipe, "blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    # S15/R-S13-2: pipes are drawn through HISM instances, so the parent material
    # and both instances need the InstancedStaticMeshes usage flag or packaged
    # builds silently fall back to the engine Default Material.
    set_prop(pipe, "used_with_static_mesh", True)
    set_prop(pipe, "used_with_instanced_static_meshes", True)
except Exception as exc:  # noqa: BLE001
    print("S13_3_ERROR load/create M_Pipe: %s" % exc)
    pipe = None

if pipe is not None:
    try:
        # UV.x along the pipe length (Cylinder UVs: x runs around, y along height/Z).
        # Use the cylinder's Y coordinate so the stripes run along the pipe axis.
        uv = create_expr(pipe, unreal.MaterialExpressionTextureCoordinate, -1500, 0)
        split = create_expr(pipe, unreal.MaterialExpressionComponentMask, -1320, 0)
        set_prop(split, "r", True)
        set_prop(split, "g", False)
        set_prop(split, "b", False)
        set_prop(split, "a", False)
        connect(uv, split)
        stripe_density = scalar(pipe, "StripeDensity", 4.0, -1320, 200)
        mul = create_expr(pipe, unreal.MaterialExpressionMultiply, -1140, 0)
        connect(split, mul, 0)
        connect(stripe_density, mul, 1)
        time = create_expr(pipe, unreal.MaterialExpressionTime, -1320, -220)
        speed = scalar(pipe, "FlowSpeed", 1.5, -1320, -400)
        time_mul = create_expr(pipe, unreal.MaterialExpressionMultiply, -1140, -220)
        connect(time, time_mul, 0)
        connect(speed, time_mul, 1)
        phase = create_expr(pipe, unreal.MaterialExpressionAdd, -960, -120)
        connect(mul, phase, 0)
        connect(time_mul, phase, 1)
        frac = create_expr(pipe, unreal.MaterialExpressionFrac, -780, -120)
        connect(phase, frac)
        # 0..1 saw -> sin(pi * frac) for soft stripes.
        pi = scalar(pipe, "StripeSharpness", 3.1415926, -780, 120)
        sinm = create_expr(pipe, unreal.MaterialExpressionMultiply, -600, -120)
        connect(frac, sinm, 0)
        connect(pi, sinm, 1)
        sine = create_expr(pipe, unreal.MaterialExpressionSine, -420, -120)
        connect(sinm, sine)
        half = create_expr(pipe, unreal.MaterialExpressionConstant, -420, 60)
        set_prop(half, "r", 0.5)
        bright = create_expr(pipe, unreal.MaterialExpressionMultiply, -240, -120)
        connect(sine, bright, 0)
        connect(half, bright, 1)
        add_half = create_expr(pipe, unreal.MaterialExpressionAdd, -60, -120)
        connect(bright, add_half, 0)
        connect(half, add_half, 1)

        flow_color = vector(pipe, "FlowColor", unreal.LinearColor(0.10, 0.72, 0.95, 1.0), -420, 220)
        intensity = scalar(pipe, "FlowIntensity", 0.28, -420, 400)
        tint = create_expr(pipe, unreal.MaterialExpressionMultiply, 140, 200)
        connect(flow_color, tint, 0)
        connect(intensity, tint, 1)
        emissive = create_expr(pipe, unreal.MaterialExpressionMultiply, 320, 0)
        connect(add_half, emissive, 0)
        connect(tint, emissive, 1)
        emissive2 = create_expr(pipe, unreal.MaterialExpressionMultiply, 500, 0)
        set_prop(emissive2, "const_b", 4.0)
        connect(emissive, emissive2, 0)

        base = vector(pipe, "BaseColor", unreal.LinearColor(0.055, 0.07, 0.085, 1.0), -240, 500)
        rough = scalar(pipe, "Roughness", 0.34, -240, 640)
        metal = scalar(pipe, "Metallic", 0.75, -240, 760)
        spec = scalar(pipe, "Specular", 0.4, -240, 880)

        lib.connect_material_property(emissive2, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        lib.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
        lib.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
        lib.connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
        lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)
        lib.recompile_material(pipe)
        save(pipe)
        print("S13_3_INFO M_Pipe graph rebuilt (scrolling emissive stripes)")
    except Exception as exc:  # noqa: BLE001
        print("S13_3_ERROR M_Pipe graph: %s" % exc)

# ---------------------------------------------------------------- instances
PIPE_PARAMS = {
    "BaseColor": unreal.LinearColor(0.055, 0.070, 0.085, 1.0),
    "FlowColor": unreal.LinearColor(0.10, 0.72, 0.95, 1.0),
    "Roughness": 0.34,
    "Metallic": 0.75,
    "Specular": 0.40,
    "FlowSpeed": 1.5,
    "StripeDensity": 4.0,
    "StripeSharpness": 3.1415926,
    "FlowIntensity": 0.28,
}


def make_instance(name, flow_color, flow_speed, intensity):
    try:
        if unreal.EditorAssetLibrary.does_asset_exist("%s/%s" % (MAT, name)):
            mi = unreal.EditorAssetLibrary.load_asset("%s/%s" % (MAT, name))
        else:
            mi = tools.create_asset(name, MAT, unreal.MaterialInstanceConstant,
                                    unreal.MaterialInstanceConstantFactoryNew())
        if pipe is not None:
            lib.set_material_instance_parent(mi, pipe)
        for key, value in PIPE_PARAMS.items():
            if isinstance(value, unreal.LinearColor):
                lib.set_material_instance_vector_parameter_value(mi, key, value)
            else:
                lib.set_material_instance_scalar_parameter_value(mi, key, float(value))
        lib.set_material_instance_vector_parameter_value(mi, "FlowColor", flow_color)
        lib.set_material_instance_scalar_parameter_value(mi, "FlowSpeed", float(flow_speed))
        lib.set_material_instance_scalar_parameter_value(mi, "FlowIntensity", float(intensity))
        # S15/R-S13-2: resave the instance with the ISM usage flag set as an override.
        lib.set_material_usage_override(
            mi, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES, True, True)
        save(mi)
        print("S13_3_INFO %s parent=%s" % (
            name, pipe.get_path_name() if pipe is not None else "MISSING"))
        return mi
    except Exception as exc:  # noqa: BLE001
        print("S13_3_ERROR %s: %s" % (name, exc))
        return None


make_instance("MI_Pipe", unreal.LinearColor(0.10, 0.72, 0.95, 1.0), 1.5, 0.28)
make_instance("MI_PipePump", unreal.LinearColor(1.0, 0.58, 0.12, 1.0), 2.4, 0.55)

print("S13_3_PIPE_MATERIALS_DONE")
