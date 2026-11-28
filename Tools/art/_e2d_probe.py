"""E2d probe 1: dump the exact state of the veg card material chain before touching it.

Reads (never writes):
  M_VegCard_Master       shading model / blend / two-sided / expressions / property inputs
  MI_baked_*             parent + parameter overrides (textures, Tint)
  /Engine/BasicShapes/Plane  local normals + tangents (the card quad)
  grass_medium_01 mat    the 0-20 m geometry layer's material, for comparison
  enums                  MaterialShadingModel / MaterialProperty values that exist in 5.8

Output: build/e2d/probe_before.json + [E2D] log lines.
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\\\", "/").rstrip("/")
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
OUT_DIR = PROJECT_DIR + "/build/e2d"
os.makedirs(OUT_DIR, exist_ok=True)
MEL = unreal.MaterialEditingLibrary

D = {"ok": False, "errors": [], "materials": {}, "enums": {}}


def log(msg):
    print("E2D " + str(msg))
    unreal.log("E2D " + str(msg))


def enum_names(cls):
    out = {}
    for name in dir(cls):
        if name.startswith("_"):
            continue
        try:
            value = getattr(cls, name)
        except Exception:  # noqa: BLE001
            continue
        if isinstance(value, (int, int.__class__)) or hasattr(value, "name"):
            out[name] = str(value)
    return out


def material_facts(mat):
    facts = {"path": mat.get_path_name(), "class": mat.get_class().get_name()}
    for key in ("shading_model", "blend_mode", "two_sided", "opacity_mask_clip_value",
                "used_with_static_mesh", "used_with_instanced_static_meshes",
                "used_with_skeletal_mesh", "used_with_particle_sprites",
                "dithered_lod_transition", "subsurface_profile"):
        try:
            facts[key] = str(mat.get_editor_property(key))
        except Exception as exc:  # noqa: BLE001
            facts[key] = "ERR: %r" % (exc,)
    nodes = []
    for expr in MEL.get_material_expressions(mat):
        row = {"name": str(expr.get_name()), "class": str(expr.get_class().get_name())}
        for prop in ("parameter_name", "default_value", "texture", "r", "g", "b", "a",
                     "coordinate_index"):
            try:
                value = expr.get_editor_property(prop)
            except Exception:  # noqa: BLE001
                continue
            if isinstance(value, unreal.Object):
                value = value.get_name() if value is not None else None
            row[prop] = str(value)
        if not hasattr(expr, "get_editor_property"):
            continue
        try:
            data = expr.get_editor_property("custom_data_index")
            row["custom_data_index"] = str(data)
        except Exception:  # noqa: BLE001
            pass
        nodes.append(row)
    facts["nodes"] = nodes
    facts["node_count"] = len(nodes)
    facts["property_inputs"] = {}
    for prop_name in ("base_color", "metallic", "specular", "roughness", "emissive_color",
                      "opacity", "opacity_mask", "normal", "world_position_offset",
                      "subsurface_color", "ambient_occlusion"):
        try:
            prop_enum = getattr(unreal.MaterialProperty, "MP_" + prop_name.upper(), None)
        except Exception:  # noqa: BLE001
            prop_enum = None
        if prop_enum is None:
            continue
        try:
            connected = MEL.get_material_property_connected_expressions(mat, prop_enum)
        except Exception:  # noqa: BLE001
            continue
        facts["property_inputs"][prop_name] = [str(e.get_name()) for e in connected if e]
    return facts


def instance_facts(path):
    mi = unreal.load_asset(path)
    if not isinstance(mi, unreal.MaterialInstanceConstant):
        return {"path": path, "missing": True}
    facts = {"path": path, "class": mi.get_class().get_name(),
             "parent": mi.get_editor_property("parent").get_path_name()
             if mi.get_editor_property("parent") else None}
    overrides = {}
    try:
        for group in (unreal.MaterialParameterAssociation.GLOBAL_PARAMETER,
                      unreal.MaterialParameterAssociation.LAYER_PARAMETER):
            for param in MEL.get_material_instance_scalar_parameter_names(mi, group) or []:
                overrides[str(param)] = {"type": "scalar",
                                         "value": MEL.get_material_instance_scalar_parameter_value(mi, str(param))}
            for param in MEL.get_material_instance_vector_parameter_names(mi, group) or []:
                overrides[str(param)] = {"type": "vector",
                                         "value": str(MEL.get_material_instance_vector_parameter_value(mi, str(param)))}
            for param in MEL.get_material_instance_texture_parameter_names(mi, group) or []:
                tex = MEL.get_material_instance_texture_parameter_value(mi, str(param))
                overrides[str(param)] = {"type": "texture",
                                         "value": tex.get_path_name() if tex else None}
    except Exception as exc:  # noqa: BLE001
        facts["override_error"] = repr(exc)
    facts["overrides"] = overrides
    return facts


def mesh_facts(path):
    mesh = unreal.load_asset(path)
    if not isinstance(mesh, unreal.StaticMesh):
        return {"path": path, "missing": True}
    facts = {"path": path, "class": mesh.get_class().get_name()}
    box = mesh.get_bounding_box()
    facts["bounds_min"] = [float(box.min.x), float(box.min.y), float(box.min.z)]
    facts["bounds_max"] = [float(box.max.x), float(box.max.y), float(box.max.z)]
    try:
        rd = mesh.get_render_data()
        lod = rd.lod_resources[0]
        facts["vertices"] = int(lod.position_vertex_buffer.get_num_vertices())
        normals = []
        for i in range(min(4, facts["vertices"])):
            normals.append([float(lod.vertex_buffer.get_vertex_normal(i).x),
                            float(lod.vertex_buffer.get_vertex_normal(i).y),
                            float(lod.vertex_buffer.get_vertex_normal(i).z)])
        facts["first_normals"] = normals
        tangents = []
        for i in range(min(4, facts["vertices"])):
            t = lod.vertex_buffer.get_vertex_tangent(i)
            tangents.append([float(t.x), float(t.y), float(t.z), float(t.w)])
        facts["first_tangents"] = tangents
    except Exception as exc:  # noqa: BLE001
        facts["render_data_error"] = repr(exc)
    try:
        mats = []
        for slot in mesh.get_editor_property("static_materials"):
            mat = slot.get_editor_property("material_interface")
            mats.append(mat.get_path_name() if mat else None)
        facts["materials"] = mats
    except Exception as exc:  # noqa: BLE001
        facts["materials_error"] = repr(exc)
    return facts


def main():
    D["enums"]["MaterialShadingModel"] = enum_names(unreal.MaterialShadingModel)
    D["enums"]["MaterialProperty"] = enum_names(unreal.MaterialProperty)
    D["enums"]["BlendMode"] = enum_names(unreal.BlendMode)

    for name in ("M_VegCard_Master", "M_VegCard_Impostor"):
        mat = unreal.load_asset(MAT + "/" + name)
        if isinstance(mat, unreal.MaterialInterface):
            D["materials"][name] = material_facts(mat)
            log("%s shading=%s blend=%s two_sided=%s nodes=%d"
                % (name, D["materials"][name]["shading_model"],
                   D["materials"][name]["blend_mode"],
                   D["materials"][name]["two_sided"], D["materials"][name]["node_count"]))
        else:
            D["errors"].append("missing " + name)

    for name in ("MI_baked_grass_gm01_tall", "MI_baked_grass_gm01_mid",
                 "MI_baked_grass_gm01_large", "MI_baked_celandine_01_c",
                 "MI_baked_grass_gm02_e", "MI_baked_fern_02_b", "MI_baked_shrub_01_a"):
        D.setdefault("instances", {})[name] = instance_facts(INST + "/" + name)

    D["mesh_plane"] = mesh_facts("/Engine/BasicShapes/Plane.Plane")

    grass_mesh = ("/Game/Realistic/Env/S28/grass_medium_01/grass_medium_01_2k/StaticMeshes/"
                  "grass_medium_01_mid_a_LOD0.grass_medium_01_mid_a_LOD0")
    D["mesh_grass_geo"] = mesh_facts(grass_mesh)
    for mat_path in (D["mesh_grass_geo"].get("materials") or []):
        if not mat_path:
            continue
        mat = unreal.load_asset(mat_path)
        if isinstance(mat, unreal.Material):
            D["materials"]["GEO_" + mat.get_name()] = material_facts(mat)
            log("GEO %s shading=%s two_sided=%s nodes=%d"
                % (mat.get_name(), D["materials"]["GEO_" + mat.get_name()]["shading_model"],
                   D["materials"]["GEO_" + mat.get_name()]["two_sided"],
                   D["materials"]["GEO_" + mat.get_name()]["node_count"]))
        elif isinstance(mat, unreal.MaterialInstanceConstant):
            D.setdefault("instances", {})["GEO_" + mat.get_name()] = instance_facts(mat_path)

    D["ok"] = not D["errors"]
    out = OUT_DIR + "/probe_before.json"
    with open(out, "w") as handle:
        json.dump(D, handle, indent=1)
    log("wrote " + out)


try:
    main()
except Exception:  # noqa: BLE001
    import traceback
    D["errors"].append(traceback.format_exc())
    with open(OUT_DIR + "/probe_before.json", "w") as handle:
        json.dump(D, handle, indent=1)
    print("E2D ERROR " + traceback.format_exc())
