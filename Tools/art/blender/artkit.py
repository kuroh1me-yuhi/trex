"""world - S7.5 parametric art kit (Blender 4.5, headless).

One module, three jobs:

1. `KIT` primitives: chamfered boxes / cylinders / cones, joined per asset, bevelled
   and triangulated -> low-poly hard-surface pieces that rebuild deterministically.
2. `build_machine(key, lod)` / `build_item(key)`: the actual 17 machine specs (S1
   machines.json `kind`s) and 23 item props (S1 items.json), all in metres:
   1 Blender unit = 1 m, Z-up, origin = footprint centre, base at Z = 0.
3. `icon_specs()`: the 100 icon list (items + machines + machine variants).

Style contract (see game/07 美术与音频.md and the S7.5 report):
white-grey body + dark grey machinery + bare metal + one cyan emissive accent,
low-poly hard surface, flat shading, no textures, no character/rig work.
"""

import math
import os
import sys

import bmesh
import bpy
from mathutils import Euler, Vector

# ---------------------------------------------------------------------------
# Materials.  Linear RGB; names are the contract with the UE import script
# (Tools/art/ue_import.py maps M_Body -> MI_Body, etc.).
# ---------------------------------------------------------------------------
# name: (base_color, roughness, metallic, emission_color, emission_strength)
MATERIALS = {
    "M_Body": ((0.72, 0.74, 0.77, 1.0), 0.45, 0.0, (0.0, 0.0, 0.0), 0.0),
    "M_Dark": ((0.045, 0.050, 0.060, 1.0), 0.62, 0.20, (0.0, 0.0, 0.0), 0.0),
    "M_Metal": ((0.30, 0.32, 0.34, 1.0), 0.35, 1.0, (0.0, 0.0, 0.0), 0.0),
    "M_Accent": ((0.02, 0.42, 0.62, 1.0), 0.30, 0.0, (0.05, 0.85, 1.0, 1.0), 3.0),
}

# Icon-only materials (never imported into UE; item props are rendered in Blender).
ICON_MATERIALS = {
    "M_OreIron": ((0.26, 0.24, 0.22, 1.0), 0.75, 0.35, (0.0, 0.0, 0.0), 0.0),
    "M_OreCopper": ((0.42, 0.24, 0.16, 1.0), 0.70, 0.40, (0.0, 0.0, 0.0), 0.0),
    "M_Coal": ((0.028, 0.028, 0.032, 1.0), 0.80, 0.0, (0.0, 0.0, 0.0), 0.0),
    "M_Stone": ((0.40, 0.40, 0.38, 1.0), 0.85, 0.0, (0.0, 0.0, 0.0), 0.0),
    "M_Oil": ((0.055, 0.045, 0.040, 1.0), 0.18, 0.0, (0.0, 0.0, 0.0), 0.0),
    "M_Rare": ((0.30, 0.16, 0.40, 1.0), 0.35, 0.30, (0.45, 0.20, 0.85, 1.0), 1.6),
    "M_Iron": ((0.55, 0.56, 0.58, 1.0), 0.38, 1.0, (0.0, 0.0, 0.0), 0.0),
    "M_Copper": ((0.72, 0.35, 0.17, 1.0), 0.32, 1.0, (0.0, 0.0, 0.0), 0.0),
    "M_Steel": ((0.38, 0.40, 0.43, 1.0), 0.30, 1.0, (0.0, 0.0, 0.0), 0.0),
    "M_Brick": ((0.52, 0.36, 0.28, 1.0), 0.80, 0.0, (0.0, 0.0, 0.0), 0.0),
    "M_Crystal": ((0.35, 0.72, 0.95, 1.0), 0.15, 0.20, (0.30, 0.70, 1.0, 1.0), 2.2),
    "M_Board": ((0.055, 0.20, 0.13, 1.0), 0.55, 0.0, (0.0, 0.0, 0.0), 0.0),
    "M_Gold": ((0.75, 0.60, 0.22, 1.0), 0.30, 1.0, (0.0, 0.0, 0.0), 0.0),
    "M_Water": ((0.10, 0.42, 0.70, 1.0), 0.12, 0.0, (0.10, 0.45, 0.80, 1.0), 1.2),
    "M_Steam": ((0.80, 0.86, 0.90, 1.0), 0.55, 0.0, (0.55, 0.70, 0.80, 1.0), 0.9),
    "M_Paper": ((0.82, 0.82, 0.78, 1.0), 0.65, 0.0, (0.0, 0.0, 0.0), 0.0),
    "M_Rubber": ((0.035, 0.035, 0.04, 1.0), 0.75, 0.0, (0.0, 0.0, 0.0), 0.0),
    # 清单第 3 项：太空/后期物品图标专用材质（模型截图用）。
    "M_Titanium": ((0.52, 0.58, 0.66, 1.0), 0.30, 0.85, (0.0, 0.0, 0.0), 0.0),
    "M_He3": ((0.55, 0.85, 0.95, 1.0), 0.25, 0.0, (0.30, 0.85, 1.0, 1.0), 2.0),
    "M_Antimatter": ((0.45, 0.10, 0.55, 1.0), 0.20, 0.0, (0.85, 0.25, 1.0, 1.0), 3.2),
    "M_Orbital": ((0.78, 0.72, 0.45, 1.0), 0.28, 0.80, (0.0, 0.0, 0.0), 0.0),
}

_MATERIAL_CACHE = {}


def material(name):
    """Create/lookup a Blender material. Keeps the material set small and stable."""
    if name in _MATERIAL_CACHE:
        return _MATERIAL_CACHE[name]
    spec = MATERIALS.get(name) or ICON_MATERIALS.get(name)
    if spec is None:
        raise KeyError("unknown material " + name)
    base, roughness, metallic, emit_color, emit_strength = spec
    base = tuple(base) + (1.0,) if len(base) == 3 else tuple(base)
    emit_color = tuple(emit_color) + (1.0,) if len(emit_color) == 3 else tuple(emit_color)
    mat = bpy.data.materials.get(name)
    if mat is None:
        mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    bsdf = nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = base
    bsdf.inputs["Roughness"].default_value = roughness
    bsdf.inputs["Metallic"].default_value = metallic
    if "Emission Color" in bsdf.inputs:
        bsdf.inputs["Emission Color"].default_value = emit_color
        bsdf.inputs["Emission Strength"].default_value = emit_strength
    else:  # older Principled layout
        bsdf.inputs["Emission"].default_value = emit_color
        bsdf.inputs["Emission Strength"].default_value = emit_strength
    _MATERIAL_CACHE[name] = mat
    return mat


# ---------------------------------------------------------------------------
# Primitives. Every primitive returns a mesh object, so a build is just a list
# of objects that `assemble()` joins.
# ---------------------------------------------------------------------------
def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    _MATERIAL_CACHE.clear()
    for block in (bpy.data.meshes, bpy.data.materials, bpy.data.objects):
        for datablock in list(block):
            block.remove(datablock)


def _object_from_bmesh(name, bm, mat_name, flat=True):
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    if flat:
        for poly in mesh.polygons:
            poly.use_smooth = False
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(material(mat_name))
    return obj


def box(name, center, size, mat="M_Body", rot=(0.0, 0.0, 0.0)):
    """Axis-aligned (or Z-rotated) box. `center` is the box centre, `size` full extents."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=Vector(size), verts=bm.verts)
    if any(rot):
        bmesh.ops.transform(bm, matrix=Euler(rot, "XYZ").to_matrix().to_4x4(), verts=bm.verts)
    bmesh.ops.translate(bm, vec=Vector(center), verts=bm.verts)
    return _object_from_bmesh(name, bm, mat)


def boxb(name, cx, cy, z0, sx, sy, sz, mat="M_Body", rot_z=0.0):
    """Box from a bottom-centre point (the way machines are actually laid out)."""
    return box(name, (cx, cy, z0 + sz * 0.5), (sx, sy, sz), mat, (0.0, 0.0, rot_z))


def cyl(name, cx, cy, z0, radius, height, mat="M_Metal", seg=16, r_top=None, axis="Z"):
    """Cylinder/cone with the cap at `z0` (or `cx`/`cy` for the X/Y axes)."""
    bm = bmesh.new()
    bmesh.ops.create_cone(
        bm,
        cap_ends=True,
        cap_tris=False,
        segments=seg,
        radius1=radius,
        radius2=radius if r_top is None else r_top,
        depth=height,
    )
    if axis == "X":
        bmesh.ops.transform(bm, matrix=Euler((0.0, math.pi / 2, 0.0), "XYZ").to_matrix().to_4x4(), verts=bm.verts)
        offset = Vector((cx + height * 0.5, cy, z0))
    elif axis == "Y":
        bmesh.ops.transform(bm, matrix=Euler((math.pi / 2, 0.0, 0.0), "XYZ").to_matrix().to_4x4(), verts=bm.verts)
        offset = Vector((cx, cy + height * 0.5, z0))
    else:
        offset = Vector((cx, cy, z0 + height * 0.5))
    bmesh.ops.translate(bm, vec=offset, verts=bm.verts)
    return _object_from_bmesh(name, bm, mat)


def sphere(name, center, radius, mat="M_Body", subdiv=2, scale=(1.0, 1.0, 1.0)):
    bm = bmesh.new()
    bmesh.ops.create_icosphere(bm, subdivisions=subdiv, radius=radius)
    bmesh.ops.scale(bm, vec=Vector(scale), verts=bm.verts)
    bmesh.ops.translate(bm, vec=Vector(center), verts=bm.verts)
    return _object_from_bmesh(name, bm, mat)


def torus(name, center, major_radius, minor_radius, mat="M_Copper", seg=20, sides=8, rot=(0.0, 0.0, 0.0)):
    bm = bmesh.new()
    for ring in range(seg):
        angle = 2.0 * math.pi * ring / seg
        for side in range(sides):
            side_angle = 2.0 * math.pi * side / sides
            r = major_radius + minor_radius * math.cos(side_angle)
            bm.verts.new(
                (
                    r * math.cos(angle),
                    minor_radius * math.sin(side_angle),
                    r * math.sin(angle),
                )
            )
    bm.verts.ensure_lookup_table()
    for ring in range(seg):
        for side in range(sides):
            a = ring * sides + side
            b = ring * sides + (side + 1) % sides
            c = ((ring + 1) % seg) * sides + (side + 1) % sides
            d = ((ring + 1) % seg) * sides + side
            bm.faces.new((bm.verts[a], bm.verts[b], bm.verts[c], bm.verts[d]))
    bmesh.ops.transform(bm, matrix=Euler(rot, "XYZ").to_matrix().to_4x4(), verts=bm.verts)
    bmesh.ops.translate(bm, vec=Vector(center), verts=bm.verts)
    return _object_from_bmesh(name, bm, mat)


def gear(name, cx, cy, z0, radius, thickness, teeth, mat="M_Iron", seg=16):
    """Gear = hub cylinder + N teeth boxes (low-poly, reads at 256 px)."""
    parts = [cyl(name + "_hub", cx, cy, z0, radius * 0.72, thickness, mat, seg=seg)]
    for i in range(teeth):
        angle = 2.0 * math.pi * i / teeth
        tx = cx + math.cos(angle) * radius * 0.92
        ty = cy + math.sin(angle) * radius * 0.92
        parts.append(
            box(
                name + "_t%02d" % i,
                (tx, ty, z0 + thickness * 0.5),
                (radius * 0.30, radius * 0.18, thickness),
                mat,
                (0.0, 0.0, angle),
            )
        )
    return assemble(name, parts, bevel=0.004, mode="NONE")


def rock(name, center, radius, mat, seed=0, scale=(1.0, 1.0, 0.75), roughness=0.22):
    """Deterministic jagged rock (no RNG state leaks across builds)."""
    bm = bmesh.new()
    bmesh.ops.create_icosphere(bm, subdivisions=2, radius=radius)
    for index, vert in enumerate(bm.verts):
        n = math.sin(index * 12.9898 + seed * 78.233) * 43758.5453
        jitter = 1.0 + (n - math.floor(n) - 0.5) * roughness * 2.0
        vert.co *= jitter
    bmesh.ops.scale(bm, vec=Vector(scale), verts=bm.verts)
    bmesh.ops.translate(bm, vec=Vector(center), verts=bm.verts)
    return _object_from_bmesh(name, bm, mat)


# ---------------------------------------------------------------------------
# Assembly
# ---------------------------------------------------------------------------
def assemble(name, parts, bevel=0.012, mode="ANGLE", angle=40.0, segments=1, triangulate=True):
    """Join `parts`, bevel the hard edges, triangulate -> final asset object."""
    parts = [p for p in parts if p is not None]
    if not parts:
        raise ValueError("no parts for " + name)
    bpy.ops.object.select_all(action="DESELECT")
    for obj in parts:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    if len(parts) > 1:
        bpy.ops.object.join()
    obj = bpy.context.active_object
    obj.name = name
    obj.data.name = name

    if bevel and bevel > 0.0:
        modifier = obj.modifiers.new("S75_Bevel", "BEVEL")
        modifier.width = bevel
        modifier.segments = segments
        modifier.limit_method = mode if mode in ("ANGLE", "NONE", "VGROUP", "WEIGHT") else "ANGLE"
        modifier.angle_limit = math.radians(angle)
        if hasattr(modifier, "clamp_overlap"):
            modifier.clamp_overlap = True
        else:
            modifier.use_clamp_overlap = True
        bpy.ops.object.modifier_apply(modifier=modifier.name)

    if triangulate:
        modifier = obj.modifiers.new("S75_Tri", "TRIANGULATE")
        modifier.quad_method = "BEAUTY"
        modifier.ngon_method = "BEAUTY"
        bpy.ops.object.modifier_apply(modifier=modifier.name)

    obj.data.calc_loop_triangles()
    return obj


def apply_transform(obj):
    """Freeze loc/rot/scale so the FBX carries applied transforms (1 unit = 1 m)."""
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)


def tri_count(obj):
    obj.data.calc_loop_triangles()
    return len(obj.data.loop_triangles)


def export_fbx(objects, filepath):
    """Export the listed objects (mesh only) with UE-friendly axes."""
    bpy.ops.object.select_all(action="DESELECT")
    for obj in objects:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = objects[0]
    os.makedirs(os.path.dirname(filepath), exist_ok=True)
    bpy.ops.export_scene.fbx(
        filepath=filepath,
        use_selection=True,
        apply_unit_scale=True,
        apply_scale_options="FBX_SCALE_ALL",
        axis_forward="-Y",
        axis_up="Z",
        object_types={"MESH"},
        mesh_smooth_type="FACE",
        use_mesh_modifiers=True,
        bake_space_transform=False,
        add_leaf_bones=False,
    )


# ---------------------------------------------------------------------------
# Machine kit: shared modules (base / body / tank / pipe / lamp / light band).
# Each returns parts; builders call them so the whole roster shares one language.
# ---------------------------------------------------------------------------
def k_base(fw, fh, inset=0.055, thick=0.10, mat="M_Metal", lod=0):
    """Chamfered platform under every machine (footprint fw x fh metres)."""
    return [
        boxb("base", 0.0, 0.0, 0.0, fw - inset * 2.0, fh - inset * 2.0, thick, mat),
        boxb("base_foot", 0.0, 0.0, 0.0, fw - inset * 3.2, fh - inset * 3.2, thick * 0.45, "M_Dark"),
    ]


def k_body(fw, fh, z0, z1, inset=0.16, mat="M_Body", lod=0):
    """Main housing: body block + a darker recessed lower skirt."""
    w, h = fw - inset * 2.0, fh - inset * 2.0
    parts = [boxb("body", 0.0, 0.0, z0, w, h, z1 - z0, mat)]
    return parts


def k_accent_band(fw, fh, z, height=0.045, inset=0.16, lod=0, mat="M_Accent"):
    """Cyan light band wrapping the housing (the one strong accent per machine)."""
    w, h = fw - inset * 2.0 + 0.012, fh - inset * 2.0 + 0.012
    return [boxb("band", 0.0, 0.0, z, w, h, height, mat)]


def k_lamp(x, y, z, size=0.06, lod=0, mat="M_Accent"):
    """Small status lamp; skipped on LOD1."""
    if lod:
        return []
    return [boxb("lamp", x, y, z, size, size, size, mat)]


def k_vent(x, y, z0, count=3, width=0.22, height=0.035, depth=0.02, axis="X", lod=0):
    """Dark louvre slats; skipped on LOD1."""
    if lod:
        return []
    parts = []
    for i in range(count):
        if axis == "X":
            parts.append(boxb("vent%d" % i, x, y, z0 + i * height * 2.1, depth, width, height, "M_Dark"))
        else:
            parts.append(boxb("vent%d" % i, x, y, z0 + i * height * 2.1, width, depth, height, "M_Dark"))
    return parts


def k_tank(cx, cy, z0, radius, height, seg=16, lod=0, mat="M_Body"):
    """Vertical tank: shell + two bands + top cap."""
    seg = 8 if lod else seg
    parts = [
        cyl("tank", cx, cy, z0, radius, height, mat, seg=seg),
        cyl("tank_cap", cx, cy, z0 + height, radius * 0.92, radius * 0.30, "M_Metal", seg=seg, r_top=radius * 0.55),
    ]
    if not lod:
        parts.append(cyl("tank_ring0", cx, cy, z0 + height * 0.22, radius * 1.03, height * 0.05, "M_Metal", seg=seg))
        parts.append(cyl("tank_ring1", cx, cy, z0 + height * 0.70, radius * 1.03, height * 0.05, "M_Metal", seg=seg))
    return parts


def k_pipe(x0, y0, z0, x1, y1, z1, radius=0.05, seg=10, lod=0):
    """Straight round pipe between two points (axis-aligned or diagonal in XY)."""
    dx, dy, dz = x1 - x0, y1 - y0, z1 - z0
    length = math.sqrt(dx * dx + dy * dy + dz * dz)
    if length <= 1e-6:
        return []
    seg = 6 if lod else seg
    obj = cyl("pipe", 0.0, 0.0, -length * 0.5, radius, length, "M_Metal", seg=seg)
    # cyl builds along +Z centred at origin when z0 = -length/2; rotate onto the segment.
    yaw = math.atan2(dy, dx)
    pitch = math.atan2(math.sqrt(dx * dx + dy * dy), dz)
    bmesh_obj = obj
    bpy.ops.object.select_all(action="DESELECT")
    bmesh_obj.select_set(True)
    bpy.context.view_layer.objects.active = bmesh_obj
    bmesh_obj.rotation_mode = "XYZ"
    bmesh_obj.rotation_euler = Euler((pitch, 0.0, yaw), "XYZ")
    bmesh_obj.location = Vector(((x0 + x1) * 0.5, (y0 + y1) * 0.5, (z0 + z1) * 0.5))
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    return [bmesh_obj]


def k_bolt_ring(cx, cy, z, radius, count=6, size=0.03, lod=0, mat="M_Metal"):
    if lod:
        return []
    parts = []
    for i in range(count):
        angle = 2.0 * math.pi * i / count
        parts.append(
            boxb("bolt%d" % i, cx + math.cos(angle) * radius, cy + math.sin(angle) * radius, z,
                 size, size, size * 0.6, mat)
        )
    return parts


# ---------------------------------------------------------------------------
# The 17 machine builders. Signature: (lod) -> list of parts; `lod` = 0/1.
# Footprints come from Data/machines.json (width x height in tiles, 1 tile = 1 m).
# ---------------------------------------------------------------------------
def m_miner(lod=0):
    seg = 8 if lod else 16
    parts = k_base(2.0, 2.0, lod=lod)
    parts += k_body(2.0, 2.0, 0.10, 1.00, lod=lod)
    parts += k_accent_band(2.0, 2.0, 0.94, lod=lod)
    # drill tower + drill head + corner legs
    parts.append(cyl("tower", 0.0, 0.0, 1.00, 0.34, 1.15, "M_Metal", seg=seg))
    parts.append(cyl("tower_cap", 0.0, 0.0, 2.15, 0.40, 0.10, "M_Body", seg=seg))
    parts.append(cyl("drill", 0.0, 0.0, 2.25, 0.10, 0.42, "M_Metal", seg=seg, r_top=0.0))
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        parts.append(boxb("leg%d%d" % (sx, sy), sx * 0.78, sy * 0.78, 0.10, 0.10, 0.10, 0.95, "M_Dark"))
    # output chute toward -X
    parts.append(boxb("chute", -1.02, 0.0, 0.34, 0.30, 0.42, 0.16, "M_Dark", rot_z=0.0))
    parts.append(boxb("chute_lip", -1.20, 0.0, 0.24, 0.10, 0.42, 0.26, "M_Metal"))
    parts += k_lamp(0.70, 0.70, 1.04, lod=lod)
    parts += k_vent(0.0, -0.92, 0.30, count=3, lod=lod)
    return parts


def m_furnace(lod=0):
    seg = 8 if lod else 16
    parts = k_base(2.0, 2.0, lod=lod)
    parts += k_body(2.0, 2.0, 0.10, 1.15, lod=lod)
    # glowing mouth + hood
    parts.append(boxb("mouth", -0.86, 0.0, 0.34, 0.10, 0.76, 0.46, "M_Dark"))
    parts.append(boxb("mouth_glow", -0.90, 0.0, 0.38, 0.06, 0.62, 0.34, "M_Accent"))
    parts.append(boxb("hood", 0.0, 0.0, 1.15, 1.52, 1.52, 0.10, "M_Metal"))
    # chimney with a cap
    parts.append(cyl("chimney", 0.55, 0.55, 1.25, 0.20, 0.85, "M_Metal", seg=seg))
    parts.append(cyl("chimney_cap", 0.55, 0.55, 2.10, 0.26, 0.08, "M_Dark", seg=seg))
    # hopper on top
    parts.append(cyl("hopper", -0.55, 0.55, 1.25, 0.30, 0.30, "M_Dark", seg=seg, r_top=0.16))
    parts += k_accent_band(2.0, 2.0, 1.02, lod=lod)
    parts += k_lamp(0.72, -0.72, 1.18, lod=lod)
    parts += k_vent(0.0, -0.92, 0.55, count=4, lod=lod)
    return parts


def m_assembler(lod=0):
    seg = 8 if lod else 16
    parts = k_base(3.0, 3.0, lod=lod)
    parts += k_body(3.0, 3.0, 0.10, 1.05, lod=lod)
    # work platform + two arms with claws
    parts.append(boxb("plat", 0.0, 0.0, 1.05, 2.20, 2.20, 0.12, "M_Metal"))
    for sx in (-1, 1):
        parts.append(boxb("arm_base%d" % sx, sx * 0.86, 0.0, 1.17, 0.26, 0.26, 0.16, "M_Dark"))
        parts.append(cyl("arm%d" % sx, sx * 0.86, 0.0, 1.33, 0.10, 0.62, "M_Metal", seg=seg))
        parts.append(boxb("arm_head%d" % sx, sx * 0.52, 0.0, 1.85, 0.50, 0.14, 0.14, "M_Body"))
        parts.append(boxb("claw%d" % sx, sx * 0.26, 0.0, 1.80, 0.08, 0.20, 0.22, "M_Dark"))
    # rotating ring + centre work head
    parts.append(cyl("ring", 0.0, 0.0, 1.17, 0.42, 0.10, "M_Dark", seg=seg))
    parts.append(cyl("head", 0.0, 0.0, 1.27, 0.20, 0.55, "M_Body", seg=seg))
    parts += k_accent_band(3.0, 3.0, 0.92, lod=lod)
    parts += k_lamp(1.22, 1.22, 1.08, lod=lod)
    parts += k_vent(0.0, -1.36, 0.35, count=4, width=0.30, lod=lod)
    return parts


def m_crusher(lod=0):
    seg = 8 if lod else 16
    parts = k_base(2.0, 2.0, lod=lod)
    parts += k_body(2.0, 2.0, 0.10, 1.30, lod=lod)
    # intake funnel
    parts.append(cyl("funnel", 0.0, 0.0, 1.30, 0.62, 0.34, "M_Dark", seg=seg, r_top=0.78))
    # two visible rollers behind a dark window
    parts.append(boxb("window", -0.88, 0.0, 0.30, 0.07, 1.10, 0.72, "M_Dark"))
    for sy in (-1, 1):
        parts.append(cyl("roller%d" % sy, 0.0, sy * 0.32, 0.30, 0.24, 0.86, "M_Metal", seg=seg, axis="X"))
    parts += k_accent_band(2.0, 2.0, 1.16, lod=lod)
    parts += k_lamp(0.72, 0.72, 1.34, lod=lod)
    parts += k_bolt_ring(0.0, 0.0, 1.30, 0.68, count=8, lod=lod)
    return parts


def m_foundry(lod=0):
    seg = 8 if lod else 16
    parts = k_base(3.0, 3.0, lod=lod)
    parts += k_body(3.0, 3.0, 0.10, 1.10, lod=lod)
    # big melt tank + spout + chimney
    parts += k_tank(-0.55, 0.0, 1.10, 0.78, 1.10, seg=seg, lod=lod)
    parts.append(boxb("spout", 0.82, 0.0, 0.60, 0.70, 0.34, 0.18, "M_Metal"))
    parts.append(boxb("spout_glow", 1.18, 0.0, 0.52, 0.06, 0.26, 0.14, "M_Accent"))
    parts.append(cyl("chimney", 0.95, 0.95, 1.10, 0.24, 1.55, "M_Metal", seg=seg))
    parts.append(cyl("chimney_cap", 0.95, 0.95, 2.65, 0.30, 0.10, "M_Dark", seg=seg))
    parts += k_accent_band(3.0, 3.0, 0.98, lod=lod)
    parts += k_lamp(-0.55, 0.55, 2.22, lod=lod)
    parts += k_vent(0.0, -1.36, 0.40, count=4, width=0.30, lod=lod)
    return parts


def m_chemical(lod=0):
    seg = 8 if lod else 16
    parts = k_base(3.0, 3.0, lod=lod)
    parts += k_body(3.0, 3.0, 0.10, 0.80, lod=lod)
    # three tanks of decreasing height, piped together
    parts += k_tank(-0.78, 0.55, 0.80, 0.44, 1.65, seg=seg, lod=lod)
    parts += k_tank(0.10, 0.55, 0.80, 0.44, 1.30, seg=seg, lod=lod)
    parts += k_tank(0.95, 0.55, 0.80, 0.36, 1.00, seg=seg, lod=lod)
    parts += k_pipe(-0.78, 0.55, 1.95, 0.10, 0.55, 1.65, 0.055, lod=lod)
    parts += k_pipe(0.10, 0.55, 1.60, 0.95, 0.55, 1.30, 0.048, lod=lod)
    # front control wall with accent strip
    parts.append(boxb("panel", 0.0, -0.86, 0.20, 2.10, 0.22, 0.95, "M_Body"))
    parts.append(boxb("panel_accent", 0.0, -0.98, 0.72, 1.70, 0.06, 0.09, "M_Accent"))
    for i, x in enumerate((-0.60, -0.20, 0.20, 0.60)):
        parts += k_lamp(x, -0.99, 0.42, size=0.055, lod=lod)
    parts += k_vent(0.0, -1.36, 0.20, count=3, width=0.28, lod=lod)
    return parts


def m_belt(tier=1, lod=0):
    """1x1 belt segment; tier is shown by tier-count cyan stripes (style stays cyan)."""
    seg = 8 if lod else 12
    parts = k_base(1.0, 1.0, inset=0.03, thick=0.06, lod=lod)
    # side rails
    for sy in (-1, 1):
        parts.append(boxb("rail%d" % sy, 0.0, sy * 0.44, 0.06, 0.94, 0.08, 0.10, "M_Body"))
    # belt deck + rollers
    parts.append(boxb("deck", 0.0, 0.0, 0.06, 0.86, 0.80, 0.055, "M_Dark"))
    roller_count = 4 if lod else 6
    for i in range(roller_count):
        x = -0.34 + (0.68 * i) / max(1, roller_count - 1)
        parts.append(cyl("roller%d" % i, x, 0.0, 0.10, 0.045, 0.80, "M_Metal", seg=seg, axis="Y"))
    # tier stripes on both rails
    for sy in (-1, 1):
        for s in range(tier):
            parts.append(boxb("stripe%d_%d" % (sy, s), -0.30 + 0.30 * s, sy * 0.485, 0.09, 0.16, 0.02, 0.045, "M_Accent"))
    parts += k_lamp(0.42, 0.42, 0.135, size=0.04, lod=lod)
    return parts


def m_inserter(lod=0):
    seg = 8 if lod else 12
    parts = k_base(1.0, 1.0, inset=0.10, thick=0.08, lod=lod)
    # pillar + rotating shoulder + arm + claw
    parts.append(cyl("pillar", 0.0, 0.0, 0.08, 0.17, 0.34, "M_Metal", seg=seg))
    parts.append(cyl("shoulder", 0.0, 0.0, 0.42, 0.20, 0.10, "M_Body", seg=seg))
    parts.append(boxb("arm", 0.22, 0.0, 0.50, 0.52, 0.10, 0.09, "M_Body"))
    parts.append(boxb("claw_a", 0.46, 0.0, 0.56, 0.10, 0.16, 0.06, "M_Dark"))
    parts.append(boxb("claw_b", 0.46, 0.0, 0.40, 0.10, 0.16, 0.06, "M_Dark"))
    parts += k_accent_band(1.0, 1.0, 0.14, inset=0.24, height=0.03, lod=lod)
    parts += k_lamp(-0.30, -0.30, 0.17, size=0.05, lod=lod)
    return parts


def m_generator(lod=0):
    seg = 8 if lod else 16
    parts = k_base(3.0, 2.0, lod=lod)
    parts += k_body(3.0, 2.0, 0.10, 1.25, inset=0.14, lod=lod)
    # turbine ring on -X, exhausts on +X, fuel hatch in front
    parts.append(cyl("turbine", -1.32, 0.0, 0.55, 0.52, 0.22, "M_Metal", seg=seg, axis="X"))
    parts.append(cyl("turbine_hub", -1.58, 0.0, 0.55, 0.16, 0.12, "M_Dark", seg=seg, axis="X"))
    for sy in (-0.45, 0.45):
        parts.append(cyl("stack%d" % int(sy * 10), 0.95, sy, 1.25, 0.17, 0.72, "M_Metal", seg=seg))
        parts.append(cyl("stack_cap%d" % int(sy * 10), 0.95, sy, 1.97, 0.21, 0.07, "M_Dark", seg=seg))
    parts.append(boxb("hatch", 0.0, -1.0, 0.28, 1.10, 0.10, 0.60, "M_Dark"))
    parts += k_accent_band(3.0, 2.0, 1.10, inset=0.14, lod=lod)
    parts += k_lamp(-0.95, -0.95, 1.14, lod=lod)
    parts += k_vent(0.0, 1.0, 0.30, count=3, width=0.55, axis="Y", lod=lod)
    return parts


def m_power_pole(lod=0):
    seg = 8 if lod else 12
    parts = k_base(1.0, 1.0, inset=0.16, thick=0.16, lod=lod)
    parts.append(cyl("pole", 0.0, 0.0, 0.16, 0.11, 4.30, "M_Metal", seg=seg, r_top=0.07))
    parts.append(boxb("crossarm", 0.0, 0.0, 3.95, 0.10, 1.30, 0.10, "M_Body"))
    for sy in (-0.55, 0.0, 0.55):
        parts.append(cyl("insul%d" % int(sy * 100), 0.0, sy, 4.05, 0.045, 0.12, "M_Accent", seg=6))
    parts.append(cyl("tip", 0.0, 0.0, 4.46, 0.10, 0.12, "M_Dark", seg=seg))
    parts += k_lamp(0.24, 0.0, 3.60, size=0.06, lod=lod)
    return parts


def m_tank(lod=0):
    seg = 10 if lod else 20
    parts = k_base(2.0, 2.0, lod=lod)
    parts += k_tank(0.0, 0.0, 0.10, 0.86, 2.10, seg=seg, lod=lod)
    # ladder + gauge + hatch
    for sy in (-0.10, 0.10):
        parts.append(boxb("ladder%d" % int(sy * 100), 0.92, sy, 0.20, 0.05, 0.04, 1.85, "M_Metal"))
    if not lod:
        for i in range(7):
            parts.append(boxb("rung%d" % i, 0.92, 0.0, 0.30 + i * 0.26, 0.05, 0.24, 0.03, "M_Metal"))
    parts.append(cyl("hatch", 0.0, 0.0, 2.20, 0.30, 0.10, "M_Dark", seg=seg))
    parts += k_accent_band(2.0, 2.0, 0.95, inset=0.0, height=0.05, lod=lod)
    parts += k_lamp(0.0, -0.96, 1.45, lod=lod)
    return parts


def m_chest(lod=0):
    parts = k_base(1.0, 1.0, inset=0.06, thick=0.07, lod=lod)
    parts.append(boxb("chest", 0.0, 0.0, 0.07, 0.86, 0.78, 0.42, "M_Body"))
    parts.append(boxb("lid", 0.0, 0.0, 0.49, 0.90, 0.82, 0.10, "M_Metal"))
    parts.append(boxb("latch", 0.0, -0.42, 0.30, 0.16, 0.06, 0.18, "M_Accent"))
    if not lod:
        for sy in (-1, 1):
            parts.append(boxb("strap%d" % sy, 0.0, sy * 0.30, 0.47, 0.88, 0.06, 0.14, "M_Dark"))
    parts += k_lamp(0.36, 0.34, 0.60, size=0.045, lod=lod)
    return parts


def m_lab(lod=0):
    seg = 8 if lod else 16
    parts = k_base(3.0, 3.0, lod=lod)
    parts += k_body(3.0, 3.0, 0.10, 1.20, lod=lod)
    parts.append(cyl("dome", 0.0, 0.0, 1.30, 0.92, 0.62, "M_Body", seg=seg, r_top=0.30))
    parts.append(cyl("dome_cap", 0.0, 0.0, 1.92, 0.18, 0.10, "M_Metal", seg=seg))
    parts.append(cyl("dish", 0.85, 0.85, 1.30, 0.34, 0.30, "M_Metal", seg=seg))
    parts.append(boxb("dish_arm", 0.85, 0.85, 1.20, 0.10, 0.10, 0.30, "M_Dark"))
    # data screen on the front
    parts.append(boxb("screen", 0.0, -1.46, 0.34, 1.30, 0.06, 0.62, "M_Dark"))
    parts.append(boxb("screen_glow", 0.0, -1.50, 0.44, 1.10, 0.03, 0.42, "M_Accent"))
    parts += k_accent_band(3.0, 3.0, 1.06, lod=lod)
    parts += k_lamp(1.18, -1.18, 1.24, lod=lod)
    return parts


def m_turret(lod=0):
    seg = 8 if lod else 12
    parts = k_base(1.0, 1.0, inset=0.14, thick=0.10, lod=lod)
    parts.append(cyl("pedestal", 0.0, 0.0, 0.10, 0.30, 0.34, "M_Metal", seg=seg))
    parts.append(boxb("head", 0.0, 0.0, 0.44, 0.62, 0.56, 0.30, "M_Body"))
    for sy in (-0.12, 0.12):
        parts.append(cyl("barrel%d" % int(sy * 100), 0.30, sy, 0.54, 0.055, 0.62, "M_Dark", seg=seg, axis="X"))
    parts.append(boxb("mag", -0.30, 0.0, 0.40, 0.16, 0.26, 0.26, "M_Dark"))
    parts += k_lamp(0.0, -0.30, 0.62, size=0.05, lod=lod)
    parts += k_accent_band(1.0, 1.0, 0.20, inset=0.22, height=0.035, lod=lod)
    return parts


def m_wall(lod=0):
    parts = k_base(1.0, 1.0, inset=0.05, thick=0.08, lod=lod)
    parts.append(boxb("wall", 0.0, 0.0, 0.08, 0.92, 0.30, 1.28, "M_Body"))
    parts.append(boxb("trim", 0.0, 0.0, 1.36, 0.96, 0.36, 0.08, "M_Metal"))
    if not lod:
        for i in range(3):
            parts.append(boxb("rib%d" % i, -0.30 + 0.30 * i, 0.0, 0.10, 0.06, 0.34, 1.22, "M_Dark"))
    parts.append(boxb("wall_accent", 0.0, 0.0, 1.14, 0.96, 0.32, 0.04, "M_Accent"))
    return parts


MACHINES = {
    "miner": {"asset": "SM_Miner", "builder": m_miner, "footprint": (2, 2), "powered": True},
    "furnace": {"asset": "SM_Furnace", "builder": m_furnace, "footprint": (2, 2), "powered": True},
    "assembler": {"asset": "SM_Assembler", "builder": m_assembler, "footprint": (3, 3), "powered": True},
    "crusher": {"asset": "SM_Crusher", "builder": m_crusher, "footprint": (2, 2), "powered": True},
    "foundry": {"asset": "SM_Foundry", "builder": m_foundry, "footprint": (3, 3), "powered": True},
    "chemical_plant": {"asset": "SM_ChemicalPlant", "builder": m_chemical, "footprint": (3, 3), "powered": True},
    "belt_t1": {"asset": "SM_BeltT1", "builder": lambda lod=0: m_belt(1, lod), "footprint": (1, 1), "powered": False},
    "belt_t2": {"asset": "SM_BeltT2", "builder": lambda lod=0: m_belt(2, lod), "footprint": (1, 1), "powered": False},
    "belt_t3": {"asset": "SM_BeltT3", "builder": lambda lod=0: m_belt(3, lod), "footprint": (1, 1), "powered": False},
    "inserter": {"asset": "SM_Inserter", "builder": m_inserter, "footprint": (1, 1), "powered": True},
    "generator": {"asset": "SM_Generator", "builder": m_generator, "footprint": (3, 2), "powered": False},
    "power_pole": {"asset": "SM_PowerPole", "builder": m_power_pole, "footprint": (1, 1), "powered": False},
    "storage_tank": {"asset": "SM_StorageTank", "builder": m_tank, "footprint": (2, 2), "powered": False},
    "chest": {"asset": "SM_Chest", "builder": m_chest, "footprint": (1, 1), "powered": False},
    "lab": {"asset": "SM_Lab", "builder": m_lab, "footprint": (3, 3), "powered": True},
    "gun_turret": {"asset": "SM_GunTurret", "builder": m_turret, "footprint": (1, 1), "powered": True},
    "wall": {"asset": "SM_Wall", "builder": m_wall, "footprint": (1, 1), "powered": False},
}


def ucx_hulls(key, footprint, height):
    """Authored collision hulls: one box for the base, one for the tall housing."""
    fw, fh = footprint
    hulls = [
        ("UCX_%s_00" % key, (fw - 0.12, fh - 0.12, min(height, 0.45)), height * 0.5),
        ("UCX_%s_01" % key, (fw - 0.30, fh - 0.30, max(0.30, height - 0.60)), 0.45 + (height - 0.60) * 0.5),
    ]
    return hulls


def build_machine(key, lod=0, name=None):
    spec = MACHINES[key]
    parts = spec["builder"](lod)
    asset_name = name or spec["asset"]
    # UE 5.8's Interchange FBX translator groups LODs by the "LODxx_Name" pattern.
    object_name = ("LOD1_" + asset_name) if lod else asset_name
    bevel = 0.0 if lod else 0.012
    obj = assemble(object_name, parts, bevel=bevel, segments=1)
    apply_transform(obj)
    return obj


def machine_height(key, lod=0):
    """Measured height of the built LOD0 mesh (used for collision + icon framing)."""
    spec = MACHINES[key]
    parts = spec["builder"](lod)
    obj = assemble("_measure", parts, bevel=0.0, triangulate=False)
    zmax = max(v.co.z for v in obj.data.vertices)
    bpy.data.objects.remove(obj, do_unlink=True)
    return zmax


# ---------------------------------------------------------------------------
# Item props (23 non-building items; the 17 building items reuse the machines).
# ---------------------------------------------------------------------------
def i_ore(color_mat, seed, radius=0.42):
    parts = [
        rock("rock_a", (0.0, 0.0, radius * 0.75), radius, color_mat, seed=seed, scale=(1.0, 0.92, 0.78)),
        rock("rock_b", (radius * 0.55, radius * 0.35, radius * 0.42), radius * 0.52, color_mat, seed=seed + 3,
             scale=(1.0, 1.05, 0.8)),
        rock("rock_c", (-radius * 0.50, radius * 0.30, radius * 0.36), radius * 0.42, color_mat, seed=seed + 7,
             scale=(1.0, 0.95, 0.85)),
    ]
    return parts


def i_ingot(mat):
    parts = []
    for index, dz in enumerate((0.0, 0.14, 0.28)):
        offset = (index % 2) * 0.06 - 0.03
        parts.append(boxb("bar%d" % index, offset, 0.0, dz, 0.72, 0.30, 0.13, mat))
    return parts


def i_plate(mat):
    return [
        boxb("plate0", 0.0, 0.0, 0.0, 0.78, 0.56, 0.07, mat),
        boxb("plate1", 0.04, 0.03, 0.07, 0.72, 0.52, 0.07, mat),
        boxb("plate2", -0.02, -0.02, 0.14, 0.66, 0.48, 0.06, mat),
    ]


def i_brick():
    parts = []
    for row in range(3):
        for col in range(2):
            parts.append(boxb("brick%d_%d" % (row, col), (col - 0.5) * 0.38, 0.0, row * 0.14,
                              0.34, 0.62, 0.13, "M_Brick"))
    return parts


def i_crystal():
    parts = [
        cyl("crystal_a", 0.0, 0.0, 0.05, 0.20, 0.62, "M_Crystal", seg=6, r_top=0.05),
        cyl("crystal_b", 0.26, 0.10, 0.02, 0.13, 0.44, "M_Crystal", seg=6, r_top=0.03),
        cyl("crystal_c", -0.20, 0.16, 0.02, 0.10, 0.34, "M_Crystal", seg=6, r_top=0.03),
        cyl("crystal_base", 0.0, 0.0, 0.0, 0.32, 0.06, "M_Stone", seg=8),
    ]
    return parts


def i_gear():
    return [gear("gear", 0.0, 0.0, 0.06, 0.42, 0.12, 10, "M_Iron", seg=18)]


def i_cable():
    return [
        torus("cable_a", (0.0, 0.0, 0.16), 0.30, 0.075, "M_Copper", seg=18, sides=8, rot=(math.pi / 2, 0.0, 0.0)),
        torus("cable_b", (0.10, 0.0, 0.34), 0.22, 0.070, "M_Copper", seg=16, sides=8, rot=(math.pi / 2, 0.3, 0.0)),
    ]


def i_board(advanced=False):
    parts = [
        boxb("board", 0.0, 0.0, 0.0, 0.86, 0.60, 0.06, "M_Board"),
        boxb("chip0", -0.16, 0.06, 0.06, 0.26, 0.22, 0.06, "M_Dark"),
        boxb("chip1", 0.22, -0.10, 0.06, 0.16, 0.16, 0.05, "M_Dark"),
        boxb("trace0", 0.0, 0.24, 0.06, 0.62, 0.05, 0.02, "M_Gold"),
        boxb("trace1", 0.0, -0.24, 0.06, 0.54, 0.04, 0.02, "M_Gold"),
    ]
    if advanced:
        parts += [
            boxb("chip2", 0.06, 0.20, 0.06, 0.20, 0.12, 0.08, "M_Dark"),
            boxb("led", -0.36, -0.20, 0.06, 0.06, 0.06, 0.04, "M_Accent"),
            boxb("heatsink", 0.30, 0.18, 0.06, 0.18, 0.16, 0.10, "M_Metal"),
        ]
    return parts


def i_motor():
    return [
        cyl("motor_body", 0.0, 0.0, 0.10, 0.26, 0.54, "M_Metal", seg=16, axis="X"),
        cyl("motor_cap", -0.36, 0.0, 0.10, 0.28, 0.06, "M_Dark", seg=16, axis="X"),
        cyl("motor_cap2", 0.62, 0.0, 0.10, 0.24, 0.05, "M_Dark", seg=16, axis="X"),
        cyl("shaft", 0.67, 0.0, 0.20, 0.05, 0.30, "M_Iron", seg=10, axis="X"),
        boxb("mount", 0.10, 0.0, 0.0, 0.50, 0.42, 0.10, "M_Dark"),
    ]


def i_fuel():
    return [
        boxb("briq0", -0.18, 0.0, 0.0, 0.36, 0.40, 0.20, "M_Rubber"),
        boxb("briq1", 0.20, 0.02, 0.0, 0.34, 0.38, 0.18, "M_Rubber"),
        boxb("briq2", 0.0, 0.0, 0.20, 0.34, 0.36, 0.16, "M_Rubber"),
        boxb("briq_band", 0.0, 0.0, 0.09, 0.74, 0.10, 0.03, "M_Accent"),
    ]


def i_water():
    return [
        sphere("drop", (0.0, 0.0, 0.24), 0.30, "M_Water", subdiv=2, scale=(1.0, 1.0, 0.85)),
        cyl("drop_tip", 0.0, 0.0, 0.44, 0.14, 0.22, "M_Water", seg=12, r_top=0.02),
        cyl("ripple", 0.0, 0.0, 0.0, 0.40, 0.03, "M_Metal", seg=16, r_top=0.44),
    ]


def i_steam():
    return [
        sphere("puff_a", (-0.14, 0.0, 0.20), 0.24, "M_Steam", subdiv=2),
        sphere("puff_b", (0.16, 0.06, 0.28), 0.20, "M_Steam", subdiv=2),
        sphere("puff_c", (0.02, -0.12, 0.42), 0.16, "M_Steam", subdiv=2),
        cyl("port", 0.0, 0.0, 0.0, 0.22, 0.08, "M_Metal", seg=12),
    ]


def i_pack():
    return [
        boxb("pack", 0.0, 0.0, 0.0, 0.62, 0.44, 0.42, "M_Paper"),
        boxb("band", 0.0, 0.0, 0.16, 0.66, 0.48, 0.08, "M_Accent"),
        boxb("label", 0.0, -0.23, 0.26, 0.30, 0.02, 0.10, "M_Dark"),
    ]


# ---------------------------------------------------------------------------
# 清单第 3 项：缺失图标的物品模型（模型截图）。太空/后期物品与 refinery/splitter/
# merger 三台后期机器在 Data 表里有 Item 定义但没有图标资产；这里用同一套 KIT
# 原语补上低模道具，交给 gen_icons.py 渲染成 T_Icon_* PNG。
# ---------------------------------------------------------------------------
def i_titanium_ore():
    return i_ore("M_Titanium", 11, radius=0.46)


def i_glow_tank(mat):
    return [
        cyl("tank", 0.0, 0.0, 0.0, 0.30, 0.62, "M_Metal", seg=16),
        cyl("core", 0.0, 0.0, 0.10, 0.24, 0.42, mat, seg=14),
        cyl("cap", 0.0, 0.0, 0.62, 0.16, 0.10, "M_Dark", seg=12),
    ]


def i_alloy():
    return i_ingot("M_Orbital")


def i_frame():
    parts = []
    for sx in (-0.42, 0.42):
        parts.append(boxb("beam_x%d" % (sx > 0), 0.0, sx, 0.0, 0.90, 0.12, 0.12, "M_Orbital"))
        parts.append(boxb("beam_y%d" % (sx > 0), sx, 0.0, 0.0, 0.12, 0.90, 0.12, "M_Orbital"))
    for dx in (-0.36, 0.36):
        for dy in (-0.36, 0.36):
            parts.append(cyl("node", dx, dy, 0.0, 0.09, 0.22, "M_Accent", seg=8))
    return parts


def i_satellite(panel_mat="M_Crystal"):
    parts = [
        boxb("bus", 0.0, 0.0, 0.06, 0.34, 0.34, 0.36, "M_Body"),
        boxb("panel_l", -0.34, 0.0, 0.12, 0.46, 0.30, 0.04, panel_mat),
        boxb("panel_r", 0.34, 0.0, 0.12, 0.46, 0.30, 0.04, panel_mat),
        cyl("dish", 0.0, 0.0, 0.42, 0.20, 0.10, "M_Metal", seg=12, r_top=0.04),
    ]
    return parts


def i_module(mat="M_Body"):
    return [
        boxb("base", 0.0, 0.0, 0.0, 0.78, 0.70, 0.12, "M_Dark"),
        cyl("dome", 0.0, 0.0, 0.12, 0.34, 0.34, mat, seg=16, r_top=0.20),
        cyl("antenna", 0.0, 0.0, 0.46, 0.05, 0.28, "M_Accent", seg=8),
    ]


def i_ring_core():
    return [
        torus("ring", (0.0, 0.0, 0.30), 0.42, 0.09, "M_Orbital", seg=20, sides=8),
        sphere("core", (0.0, 0.0, 0.30), 0.22, "M_Antimatter", subdiv=2),
        cyl("base", 0.0, 0.0, 0.0, 0.28, 0.10, "M_Dark", seg=12),
    ]


def i_elevator():
    return [
        boxb("base", 0.0, 0.0, 0.0, 0.30, 0.30, 0.10, "M_Dark"),
        boxb("cable", 0.0, 0.0, 0.10, 0.06, 0.06, 0.82, "M_Orbital"),
        torus("ring", (0.0, 0.0, 0.46), 0.26, 0.05, "M_Accent", seg=16, sides=6,
              rot=(math.pi / 2, 0.0, 0.0)),
    ]


def i_collider():
    parts = [torus("ring", (0.0, 0.0, 0.26), 0.44, 0.10, "M_Metal", seg=20, sides=8,
                   rot=(math.pi / 2, 0.0, 0.0))]
    for i in range(6):
        a = 2.0 * math.pi * i / 6.0
        parts.append(cyl("mag", math.cos(a) * 0.44, math.sin(a) * 0.44, 0.26,
                         0.07, 0.16, "M_Accent", seg=8, axis="Z"))
    parts.append(sphere("core", (0.0, 0.0, 0.26), 0.14, "M_Antimatter", subdiv=2))
    return parts


def i_splitter():
    return [
        boxb("body", 0.0, 0.0, 0.0, 0.72, 0.56, 0.22, "M_Body"),
        boxb("in", -0.46, 0.0, 0.08, 0.24, 0.16, 0.12, "M_Metal"),
        boxb("out_a", 0.42, 0.20, 0.08, 0.26, 0.14, 0.12, "M_Accent"),
        boxb("out_b", 0.42, -0.20, 0.08, 0.26, 0.14, 0.12, "M_Accent"),
    ]


def i_merger():
    return [
        boxb("body", 0.0, 0.0, 0.0, 0.72, 0.56, 0.22, "M_Body"),
        boxb("in_a", -0.44, 0.20, 0.08, 0.26, 0.14, 0.12, "M_Accent"),
        boxb("in_b", -0.44, -0.20, 0.08, 0.26, 0.14, 0.12, "M_Accent"),
        boxb("out", 0.46, 0.0, 0.08, 0.24, 0.16, 0.12, "M_Metal"),
    ]


def i_refinery():
    return [
        boxb("base", 0.0, 0.0, 0.0, 0.80, 0.62, 0.14, "M_Dark"),
        cyl("tower", -0.18, 0.0, 0.14, 0.24, 0.58, "M_Metal", seg=16),
        cyl("tower2", 0.24, 0.0, 0.14, 0.18, 0.44, "M_Body", seg=14),
        torus("pipe", (0.0, 0.0, 0.44), 0.30, 0.05, "M_Accent", seg=16, sides=6,
              rot=(math.pi / 2, 0.0, 0.0)),
    ]


ITEMS = {
    "magnetite_ore": lambda: i_ore("M_OreIron", 1),
    "chalcopyrite_ore": lambda: i_ore("M_OreCopper", 2),
    "coal": lambda: i_ore("M_Coal", 3),
    "stone": lambda: i_ore("M_Stone", 4),
    "oilsands": lambda: [sphere("oil", (0.0, 0.0, 0.26), 0.32, "M_Oil", subdiv=2, scale=(1.0, 1.0, 0.75)),
                          cyl("oil_base", 0.0, 0.0, 0.0, 0.36, 0.06, "M_Metal", seg=14)],
    "monazite_ore": lambda: i_ore("M_Rare", 5),
    "iron_ingot": lambda: i_ingot("M_Iron"),
    "copper_ingot": lambda: i_ingot("M_Copper"),
    "steel_ingot": lambda: i_ingot("M_Steel"),
    "iron_plate": lambda: i_plate("M_Iron"),
    "copper_plate": lambda: i_plate("M_Copper"),
    "steel_plate": lambda: i_plate("M_Steel"),
    "stone_brick": i_brick,
    "rare_crystal": i_crystal,
    "iron_gear": i_gear,
    "copper_cable": i_cable,
    "circuit_board": lambda: i_board(False),
    "advanced_circuit": lambda: i_board(True),
    "electric_motor": i_motor,
    "solid_fuel": i_fuel,
    "water": i_water,
    "steam": i_steam,
    "research_pack": i_pack,
    # 清单第 3 项：太空/后期物品（对应 DataTables.h id40-58 + refinery/splitter/merger）。
    "titanium_ore": i_titanium_ore,
    "titanium_ingot": lambda: i_ingot("M_Titanium"),
    "helium3": lambda: i_glow_tank("M_He3"),
    "antimatter": lambda: i_glow_tank("M_Antimatter"),
    "orbital_alloy": i_alloy,
    "megastructure_frame": i_frame,
    "rocket_fuel": lambda: i_fuel(),
    "satellite_part": i_satellite,
    "drone_part": lambda: i_module("M_Body"),
    "elevator_cable": i_elevator,
    "research_satellite": lambda: i_satellite("M_Gold"),
    "launch_pad": lambda: i_frame(),
    "orbital_core": i_ring_core,
    "solar_satellite": lambda: i_satellite("M_Crystal"),
    "asteroid_miner": lambda: i_module("M_OreIron"),
    "drone_port": lambda: i_module("M_Metal"),
    "space_elevator": i_elevator,
    "particle_collider": i_collider,
    "restart_array_node": i_ring_core,
    "refinery": i_refinery,
    "splitter": i_splitter,
    "merger": i_merger,
}


def build_item(key):
    parts = ITEMS[key]()
    obj = assemble("SM_Item_" + key, parts, bevel=0.008, segments=1)
    apply_transform(obj)
    return obj


# ---------------------------------------------------------------------------
# Icon manifest: items (23 base + 22 late-game from 清单第 3 项) + 17 machines +
# 43 machine variants. The exact count is derived from ITEMS/MACHINES below.
# ---------------------------------------------------------------------------
DIRECTION_NAMES = ("n", "e", "s", "w")
VARIANT_MACHINES = ("belt_t1", "belt_t2", "belt_t3", "inserter", "gun_turret")
POWERED_MACHINES = ("miner", "furnace", "assembler", "crusher", "foundry",
                    "chemical_plant", "inserter", "lab", "gun_turret")
MINER_ORES = ("magnetite", "chalcopyrite", "coal", "stone", "monazite")


def icon_specs():
    """Deterministic icon list: all ITEMS + machines + variants. Order only affects the manifest."""
    specs = []
    building_items = [key for key in MACHINES]
    for key in ITEMS:
        specs.append({"name": "T_Icon_" + key, "kind": "item", "source": key, "framing": "item"})
    for key in building_items:
        specs.append({"name": "T_Icon_" + key, "kind": "item", "source": key, "framing": "item",
                      "machine": True})
    for key in MACHINES:
        specs.append({"name": "T_Icon_Machine_" + key, "kind": "machine", "source": key,
                      "framing": "machine", "machine": True})
    for key in VARIANT_MACHINES:
        for direction, label in enumerate(DIRECTION_NAMES):
            specs.append({"name": "T_Icon_Machine_%s_dir%s" % (key, label), "kind": "machine",
                          "source": key, "framing": "machine", "machine": True,
                          "yaw": direction * 90.0})
    for ore in MINER_ORES:
        specs.append({"name": "T_Icon_Machine_miner_ore_%s" % ore, "kind": "machine",
                      "source": "miner", "framing": "machine", "machine": True,
                      "accent": ore})
    for key in POWERED_MACHINES:
        specs.append({"name": "T_Icon_Machine_%s_on" % key, "kind": "machine", "source": key,
                      "framing": "machine", "machine": True, "accent": "on"})
        specs.append({"name": "T_Icon_Machine_%s_off" % key, "kind": "machine", "source": key,
                      "framing": "machine", "machine": True, "accent": "off"})
    return specs


def expected_icon_count():
    return len(icon_specs())
