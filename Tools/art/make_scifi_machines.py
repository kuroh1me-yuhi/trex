"""Procedural sci-fi machine set for world (white hull + cyan emissive + dark frame).

Usage:
  blender.exe --background --factory-startup --python make_scifi_machines.py -- <out_dir> [--preview]

Outputs one GLB per machine plus (optionally) preview PNGs rendered with EEVEE.
"""
import bpy
import bmesh
import math
import os
import sys
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
OUT = argv[0] if argv else r"E:\gameset\Art\MachineDesigns"
PREVIEW = "--preview" in argv
os.makedirs(OUT, exist_ok=True)


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def mat(name, base, metallic, rough, emit=None, emit_strength=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (*base, 1)
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = rough
    if emit:
        bsdf.inputs["Emission Color"].default_value = (*emit, 1)
        bsdf.inputs["Emission Strength"].default_value = emit_strength
    return m


M_HULL = M_FRAME = M_ACCENT = M_DARK = None


def make_materials():
    """(Re)create the shared material set. Must run after every reset()."""
    global M_HULL, M_FRAME, M_ACCENT, M_DARK
    M_HULL = mat("SciFi_Hull", (0.82, 0.85, 0.88), 0.15, 0.42)
    M_FRAME = mat("SciFi_Frame", (0.13, 0.15, 0.18), 0.85, 0.38)
    M_ACCENT = mat("SciFi_Accent", (0.05, 0.62, 0.85), 0.30, 0.30, (0.10, 0.80, 1.0), 9.0)
    M_DARK = mat("SciFi_Vent", (0.22, 0.24, 0.27), 0.60, 0.55)


def box(name, size, loc, material, bevel=0.02, rot=(0, 0, 0)):
    bpy.ops.mesh.primitive_cube_add(size=1, location=loc, rotation=rot)
    o = bpy.context.object
    o.name = name
    o.scale = (size[0] / 2, size[1] / 2, size[2] / 2)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    if bevel > 0:
        b = o.modifiers.new("Bevel", 'BEVEL')
        b.width = bevel
        b.segments = 2
        b.limit_method = 'ANGLE'
    o.data.materials.append(material)
    return o


def cyl(name, r, depth, loc, material, rot=(0, 0, 0), verts=32, bevel=0.015):
    bpy.ops.mesh.primitive_cylinder_add(radius=r, depth=depth, location=loc, rotation=rot, vertices=verts)
    o = bpy.context.object
    o.name = name
    if bevel > 0:
        b = o.modifiers.new("Bevel", 'BEVEL')
        b.width = bevel
        b.segments = 2
        b.limit_method = 'ANGLE'
    o.data.materials.append(material)
    return o


def ring(name, r, depth, loc, material, rot=(0, 0, 0)):
    bpy.ops.mesh.primitive_torus_add(major_radius=r, minor_radius=depth, location=loc, rotation=rot,
                                     major_segments=48, minor_segments=10)
    o = bpy.context.object
    o.name = name
    o.data.materials.append(material)
    return o


def panel_strip(name, size, loc, material, rot=(0, 0, 0)):
    """Thin emissive strip."""
    return box(name, (size[0], size[1], size[2]), loc, material, bevel=0.008, rot=rot)


def join(name):
    meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    for o in bpy.context.scene.objects:
        o.select_set(o in meshes)
    bpy.context.view_layer.objects.active = meshes[0]
    bpy.ops.object.join()
    obj = bpy.context.object
    obj.name = name
    bpy.ops.object.shade_smooth()
    try:
        bpy.ops.object.shade_smooth_by_angle(angle=math.radians(35))
    except Exception:
        pass
    return obj


def tri_count(obj):
    obj.data.calc_loop_triangles()
    return len(obj.data.loop_triangles)


def export(obj, name):
    path = os.path.join(OUT, f"{name}.glb")
    bpy.ops.object.select_all(action='DESELECT')
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', use_selection=True,
                              export_apply=True, export_yup=True)
    print("EXPORT", path, "TRIS", tri_count(obj))
    return path


def add_render_setup(target_size):
    bpy.ops.object.light_add(type='AREA', location=(target_size * 1.6, -target_size * 1.8, target_size * 2.0))
    k = bpy.context.object
    k.data.energy = 3000
    k.data.size = target_size * 1.5
    k.rotation_euler = (math.radians(50), 0, math.radians(35))

    bpy.ops.object.light_add(type='AREA', location=(-target_size * 1.8, -target_size * 1.0, target_size * 1.2))
    f = bpy.context.object
    f.data.energy = 900
    f.data.size = target_size * 1.6
    f.rotation_euler = (math.radians(65), 0, math.radians(-40))

    bpy.ops.object.light_add(type='AREA', location=(0, target_size * 2.0, target_size * 1.4))
    r = bpy.context.object
    r.data.energy = 1200
    r.data.size = target_size * 1.4
    r.rotation_euler = (math.radians(115), 0, 0)

    bpy.ops.mesh.primitive_plane_add(size=target_size * 8, location=(0, 0, -0.001))
    ground = bpy.context.object
    gm = bpy.data.materials.new("Ground")
    gm.use_nodes = True
    gm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.10, 0.11, 0.13, 1)
    gm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.7
    ground.data.materials.append(gm)

    cam_data = bpy.data.cameras.new("Cam")
    cam_data.lens = 50
    cam = bpy.data.objects.new("Cam", cam_data)
    bpy.context.scene.collection.objects.link(cam)
    d = target_size * 2.4
    cam.location = (d * 0.72, -d * 0.92, target_size * 0.95)
    direction = Vector((0, 0, target_size * 0.42)) - cam.location
    cam.rotation_euler = direction.to_track_quat('-Z', 'Y').to_euler()
    bpy.context.scene.camera = cam

    w = bpy.data.worlds.new("W")
    w.use_nodes = True
    w.node_tree.nodes["Background"].inputs[0].default_value = (0.03, 0.04, 0.06, 1)
    bpy.context.scene.world = w

    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE_NEXT'
    sc.render.resolution_x = 960
    sc.render.resolution_y = 960


def preview(path, size):
    add_render_setup(size)
    bpy.context.scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    print("PREVIEW", path)


# ---------------------------------------------------------------- machines

def m_smelter():
    """Tall smelter: hull cylinder, glowing core band, chimney, side vents."""
    cyl("core", 1.05, 2.2, (0, 0, 1.10), M_HULL, bevel=0.03)
    ring("hotband", 1.06, 0.055, (0, 0, 0.72), M_ACCENT)
    ring("hotband2", 1.06, 0.045, (0, 0, 1.55), M_ACCENT)
    cyl("chimney", 0.30, 1.25, (0, 0, 2.80), M_FRAME, bevel=0.02)
    ring("chimcap", 0.33, 0.05, (0, 0, 3.40), M_ACCENT)
    # base plinth
    box("plinth", (2.5, 2.5, 0.28), (0, 0, 0.14), M_FRAME, bevel=0.03)
    # ladder of vents
    for i in range(4):
        box(f"vent{i}", (0.9, 0.10, 0.16), (0, -1.05, 0.55 + i * 0.26), M_DARK, bevel=0.01)
    # feed chute
    box("chute", (1.2, 0.8, 0.5), (1.55, 0, 1.9), M_HULL, bevel=0.03, rot=(0, math.radians(18), 0))
    box("chutelip", (0.9, 0.7, 0.10), (2.0, 0, 1.72), M_ACCENT, bevel=0.01, rot=(0, math.radians(18), 0))
    return join("SM_Smelter"), 3.6


def m_assembler():
    """Assembler: cabinet with gantry and two manipulator arms."""
    box("body", (2.6, 1.9, 1.9), (0, 0, 0.95), M_HULL, bevel=0.05)
    box("base", (2.9, 2.2, 0.22), (0, 0, 0.11), M_FRAME, bevel=0.02)
    box("window", (1.7, 0.05, 0.95), (0, -0.97, 1.05), M_DARK, bevel=0.01)
    box("winled", (1.7, 0.05, 0.05), (0, -0.98, 1.58), M_ACCENT, bevel=0.005)
    # gantry
    for x in (-1.15, 1.15):
        box(f"rail{x}", (0.16, 0.24, 1.7), (x, 0.55, 2.75), M_FRAME, bevel=0.02)
    box("beam", (2.6, 0.22, 0.22), (0, 0.55, 3.55), M_FRAME, bevel=0.02)
    box("carriage", (0.55, 0.45, 0.35), (0, 0.55, 3.30), M_HULL, bevel=0.02)
    cyl("spindle", 0.10, 0.6, (0, 0.55, 2.95), M_FRAME, bevel=0.01)
    ring("spindleglow", 0.11, 0.03, (0, 0.55, 2.70), M_ACCENT)
    # arms
    for i, x in enumerate((-0.75, 0.75)):
        box(f"arm{i}", (0.22, 0.22, 0.9), (x, -0.55, 2.35), M_HULL, bevel=0.02, rot=(math.radians(18), 0, 0))
        box(f"grip{i}", (0.26, 0.18, 0.16), (x, -0.72, 1.92), M_FRAME, bevel=0.01)
        box(f"gripl{i}", (0.20, 0.03, 0.03), (x, -0.80, 1.86), M_ACCENT, bevel=0.005)
    # top vents
    for i in range(3):
        box(f"tv{i}", (0.5, 0.30, 0.06), (-0.8 + i * 0.8, 0.15, 1.92), M_DARK, bevel=0.008)
    return join("SM_Assembler"), 4.2


def m_chemplant():
    """Chemical plant: two tanks, reactor dome, pipework."""
    box("base", (3.2, 2.4, 0.25), (0, 0, 0.125), M_FRAME, bevel=0.03)
    cyl("tankA", 0.75, 2.2, (-0.85, 0, 1.35), M_HULL, bevel=0.04)
    cyl("tankB", 0.62, 1.7, (0.85, 0.35, 1.10), M_HULL, bevel=0.04)
    bpy.ops.mesh.primitive_uv_sphere_add(radius=0.72, location=(0.1, -0.55, 1.55))
    dome = bpy.context.object
    dome.name = "dome"
    dome.scale = (1, 1, 0.85)
    bpy.ops.object.transform_apply(scale=True)
    dome.data.materials.append(M_HULL)
    ring("domering", 0.74, 0.05, (0.1, -0.55, 1.18), M_ACCENT)
    for i, (x, y, h) in enumerate([(-1.55, 0.8, 1.5), (1.45, -0.5, 1.9), (0.0, 0.95, 2.3)]):
        cyl(f"pipe{i}", 0.13, h + 0.25, (x, y, (h + 0.25) / 2), M_FRAME, bevel=0.01)
        ring(f"pipecap{i}", 0.15, 0.035, (x, y, h + 0.25), M_ACCENT)
    # console bank in front of the reactor dome
    box("console", (1.1, 0.45, 0.85), (0.1, -1.35, 0.43), M_HULL, bevel=0.02)
    box("consolescreen", (0.85, 0.05, 0.30), (0.1, -1.56, 0.62), M_ACCENT, bevel=0.008)
    for i, x in enumerate((-0.42, 0.0, 0.42)):
        box(f"btn{i}", (0.12, 0.04, 0.06), (x, -1.57, 0.28), M_FRAME, bevel=0.004)
    # tank legs
    for sx, sy in ((-0.85, 0), (0.85, 0.35)):
        for dx in (-0.45, 0.45):
            for dy in (-0.35, 0.35):
                box(f"leg{sx}{dx}{dy}", (0.10, 0.10, 0.3), (sx + dx, sy + dy, 0.15), M_FRAME, bevel=0.006)
    for i in range(2):
        box(f"glowwin{i}", (0.9, 0.04, 0.12), (-0.85, -0.76 + i * 0.9, 1.15), M_ACCENT, bevel=0.005)
    return join("SM_ChemPlant"), 4.4


def m_lab():
    """Research lab: dome module + console ring + antenna."""
    cyl("drum", 1.15, 0.5, (0, 0, 0.25), M_FRAME, bevel=0.03)
    bpy.ops.mesh.primitive_uv_sphere_add(radius=1.25, location=(0, 0, 0.55))
    dome = bpy.context.object
    dome.name = "dome"
    dome.scale = (1, 1, 0.78)
    bpy.ops.object.transform_apply(scale=True)
    dome.data.materials.append(M_HULL)
    ring("domeband", 1.16, 0.055, (0, 0, 0.92), M_ACCENT)
    for i in range(4):
        a = math.radians(45 + i * 90)
        box(f"console{i}", (0.55, 0.45, 0.9), (math.cos(a) * 1.55, math.sin(a) * 1.55, 0.45),
            M_HULL, bevel=0.02, rot=(0, 0, a))
        box(f"consolescr{i}", (0.42, 0.05, 0.22), (math.cos(a) * 1.72, math.sin(a) * 1.72, 0.72),
            M_ACCENT, bevel=0.008, rot=(0, 0, a + math.pi / 2))
    cyl("mast", 0.06, 1.5, (0, 0, 2.05), M_FRAME, bevel=0.005)
    ring("mastring", 0.18, 0.025, (0, 0, 2.75), M_ACCENT)
    return join("SM_Lab"), 3.4


def m_crusher():
    """Crusher: hopper funnel + toothed rollers + motor block."""
    box("body", (2.2, 1.8, 1.5), (0, 0, 0.75), M_HULL, bevel=0.04)
    box("base", (2.5, 2.0, 0.2), (0, 0, 0.1), M_FRAME, bevel=0.02)
    # funnel: cone
    bpy.ops.mesh.primitive_cone_add(vertices=32, radius1=1.05, radius2=0.45, depth=0.9, location=(0, 0, 1.95))
    funnel = bpy.context.object
    funnel.name = "funnel"
    funnel.data.materials.append(M_HULL)
    ring("funnelring", 1.02, 0.05, (0, 0, 2.36), M_ACCENT)
    cyl("rollerA", 0.34, 1.5, (-0.32, 0, 1.25), M_FRAME, rot=(0, math.radians(90), 0), bevel=0.02)
    cyl("rollerB", 0.34, 1.5, (0.32, 0, 1.25), M_FRAME, rot=(0, math.radians(90), 0), bevel=0.02)
    box("motor", (0.7, 0.7, 0.6), (1.35, 0, 1.0), M_HULL, bevel=0.03)
    box("motorglow", (0.06, 0.4, 0.08), (1.72, 0, 1.0), M_ACCENT, bevel=0.005)
    box("outchute", (1.0, 1.2, 0.35), (0, 1.2, 0.45), M_HULL, bevel=0.02, rot=(math.radians(-12), 0, 0))
    for i in range(3):
        box(f"fin{i}", (1.0, 0.05, 0.30), (0, -0.93, 0.45 + i * 0.35), M_DARK, bevel=0.006)
    return join("SM_Crusher"), 3.6


def m_belt():
    """Sci-fi belt segment: ramp with roller array and side glow rails."""
    box("deck", (1.0, 4.0, 0.16), (0, 0, 1.0), M_FRAME, bevel=0.02, rot=(math.radians(-8), 0, 0))
    for i in range(9):
        cyl(f"roller{i}", 0.11, 0.86, (0, -1.6 + i * 0.4, 1.10 + i * 0.028), M_HULL,
            rot=(0, math.radians(90), 0), bevel=0.01)
    for side in (-0.52, 0.52):
        box(f"rail{side}", (0.06, 4.0, 0.10), (side, 0, 1.22), M_ACCENT, bevel=0.006, rot=(math.radians(-8), 0, 0))
        for y in (-1.9, 0, 1.9):
            box(f"leg{side}{y}", (0.10, 0.10, 1.0), (side, y, 0.5), M_FRAME, bevel=0.008)
    return join("SM_Belt"), 2.6


BUILDERS = [m_smelter, m_assembler, m_chemplant, m_lab, m_crusher, m_belt]

for fn in BUILDERS:
    reset()
    make_materials()
    obj, size = fn()
    name = obj.name
    path = export(obj, name)
    if PREVIEW:
        preview(os.path.join(OUT, f"{name}_preview.png"), size)
print("ALL DONE")
