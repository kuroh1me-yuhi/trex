"""Detailed sci-fi smelter (Satisfactory x Endfield flavor) + turnaround reference renders.

Blender 4.5:  blender.exe --background --factory-startup --python make_smelter_hero.py -- <out_dir>
Outputs SM_SmelterHero.glb, SM_SmelterHero_front.png / _side.png / _back.png / _hero.png (1024, white bg)
"""
import bpy
import math
import os
import sys
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
OUT = argv[0] if argv else r"E:\gameset\Art\MachineDesigns\SM_SmelterHero"
os.makedirs(OUT, exist_ok=True)

bpy.ops.wm.read_factory_settings(use_empty=True)


def mat(name, base, metallic, rough, emit=None, strength=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*base, 1)
    b.inputs["Metallic"].default_value = metallic
    b.inputs["Roughness"].default_value = rough
    if emit:
        b.inputs["Emission Color"].default_value = (*emit, 1)
        b.inputs["Emission Strength"].default_value = strength
    return m


M_HULL = mat("Hull_White", (0.86, 0.88, 0.90), 0.10, 0.35)
M_PANEL = mat("Hull_Panel", (0.70, 0.73, 0.76), 0.20, 0.45)
M_FRAME = mat("Frame_Dark", (0.10, 0.12, 0.15), 0.90, 0.32)
M_STEEL = mat("Steel_Brushed", (0.55, 0.58, 0.62), 0.95, 0.25)
M_ACCENT = mat("Accent_Cyan", (0.04, 0.55, 0.78), 0.20, 0.25, (0.10, 0.85, 1.0), 12.0)
M_YELLOW = mat("Hazard_Yellow", (0.92, 0.66, 0.06), 0.10, 0.40)
M_DARKIN = mat("Vent_Inner", (0.03, 0.04, 0.05), 0.30, 0.70)


def apply_mods(o):
    bpy.context.view_layer.objects.active = o
    for m in list(o.modifiers):
        try:
            bpy.ops.object.modifier_apply(modifier=m.name)
        except Exception:
            o.modifiers.remove(m)


def box(size, loc, material, bevel=0.015, rot=(0, 0, 0), name="part"):
    bpy.ops.mesh.primitive_cube_add(size=1, location=loc, rotation=rot)
    o = bpy.context.object
    o.name = name
    o.scale = (size[0] / 2, size[1] / 2, size[2] / 2)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    if bevel > 0:
        b = o.modifiers.new("B", 'BEVEL')
        b.width = bevel
        b.segments = 2
        b.limit_method = 'ANGLE'
        apply_mods(o)
    o.data.materials.append(material)
    return o


def cyl(r, depth, loc, material, rot=(0, 0, 0), verts=32, bevel=0.012, name="cyl"):
    bpy.ops.mesh.primitive_cylinder_add(radius=r, depth=depth, location=loc, rotation=rot, vertices=verts)
    o = bpy.context.object
    o.name = name
    if bevel > 0:
        b = o.modifiers.new("B", 'BEVEL')
        b.width = bevel
        b.segments = 2
        b.limit_method = 'ANGLE'
        apply_mods(o)
    o.data.materials.append(material)
    return o


def torus(r, minor, loc, material, rot=(0, 0, 0), name="ring"):
    bpy.ops.mesh.primitive_torus_add(major_radius=r, minor_radius=minor, location=loc, rotation=rot,
                                     major_segments=64, minor_segments=12)
    o = bpy.context.object
    o.name = name
    o.data.materials.append(material)
    return o


def sphere(r, loc, material, scale=(1, 1, 1), name="sph"):
    bpy.ops.mesh.primitive_uv_sphere_add(radius=r, location=loc, segments=40, ring_count=20)
    o = bpy.context.object
    o.name = name
    o.scale = scale
    bpy.ops.object.transform_apply(scale=True)
    o.data.materials.append(material)
    return o


# ------------------------------------------------------------------ body
H = 2.35           # main vessel height
R = 1.15           # main vessel radius

box((3.0, 3.0, 0.30), (0, 0, 0.15), M_FRAME, bevel=0.03, name="plinth")
box((2.7, 2.7, 0.10), (0, 0, 0.34), M_PANEL, bevel=0.02, name="plinth_top")

cyl(R, H, (0, 0, 0.39 + H / 2), M_HULL, name="vessel")
# segment rings
for z in (0.95, 1.55, 2.15):
    torus(R * 1.005, 0.045, (0, 0, z), M_STEEL, name=f"seam{z}")
# glowing core band
torus(R * 1.01, 0.055, (0, 0, 1.25), M_ACCENT, name="coreband")
torus(R * 1.01, 0.03, (0, 0, 1.33), M_ACCENT, name="coreband2")

# vertical ribs (8)
for i in range(8):
    a = math.radians(i * 45 + 22.5)
    box((0.10, 0.16, H * 0.86), (math.cos(a) * R * 0.99, math.sin(a) * R * 0.99, 0.39 + H / 2),
        M_PANEL, bevel=0.01, rot=(0, 0, a), name=f"rib{i}")

# dome cap + chimney
sphere(R * 0.98, (0, 0, 0.39 + H), M_HULL, scale=(1, 1, 0.5), name="domecap")
cyl(0.34, 1.55, (0, 0, 3.30), M_FRAME, name="stack")
torus(0.37, 0.05, (0, 0, 3.05), M_STEEL, name="stackring")
torus(0.40, 0.06, (0, 0, 3.95), M_ACCENT, name="stackglow")
box((0.55, 0.10, 0.10), (0, -0.33, 3.55), M_YELLOW, bevel=0.01, name="stacktag")

# intake chute (left) + outfeed spout (right)
box((1.30, 0.95, 0.55), (-1.30, 0, 2.35), M_HULL, bevel=0.03, rot=(0, math.radians(16), 0), name="intake")
box((1.05, 0.80, 0.08), (-1.72, 0, 2.20), M_ACCENT, bevel=0.01, rot=(0, math.radians(16), 0), name="intakelip")
box((0.95, 0.70, 0.45), (1.22, 0, 1.05), M_FRAME, bevel=0.02, rot=(0, math.radians(-14), 0), name="spout")
box((0.80, 0.60, 0.08), (1.55, 0, 0.86), M_ACCENT, bevel=0.01, rot=(0, math.radians(-14), 0), name="spoutlip")

# vent grilles on the vessel (front, 2 rows)
for row in range(3):
    for i in range(5):
        box((0.13, 0.05, 0.055), (-0.55 + i * 0.275, -R * 0.99, 0.72 + row * 0.30), M_DARKIN,
            bevel=0.004, name=f"grille{row}{i}")
    box((1.55, 0.035, 0.42), (0, -R * 1.005, 0.72 + row * 0.30), M_PANEL, bevel=0.006, name=f"grilleplate{row}")

# bolts around the base flange
for i in range(16):
    a = math.radians(i * 22.5)
    cyl(0.035, 0.06, (math.cos(a) * R * 1.07, math.sin(a) * R * 1.07, 0.50), M_STEEL,
        rot=(math.radians(90), 0, a), verts=10, bevel=0.004, name=f"bolt{i}")

# control console (front-left) with screen + buttons
box((0.85, 0.42, 1.05), (-1.02, -0.98, 0.53), M_PANEL, bevel=0.02, name="console")
box((0.68, 0.05, 0.42), (-1.02, -1.20, 0.80), M_DARKIN, bevel=0.008, name="screen")
box((0.60, 0.02, 0.30), (-1.02, -1.22, 0.80), M_ACCENT, bevel=0.004, name="screenglow")
for i in range(3):
    cyl(0.035, 0.03, (-1.25 + i * 0.16, -1.21, 0.42), M_YELLOW if i == 1 else M_STEEL,
        rot=(math.radians(90), 0, 0), verts=12, bevel=0.003, name=f"btn{i}")

# pipe manifold on the right side
for i, z in enumerate((1.10, 1.45, 1.80)):
    cyl(0.10, 1.05, (1.30, 0.15 + i * 0.00, z), M_STEEL, rot=(0, math.radians(90), 0), verts=20, name=f"hdr{i}")
box((0.30, 0.55, 0.95), (1.12, 0.15, 1.45), M_FRAME, bevel=0.02, name="manifold")
for i in range(3):
    box((0.06, 0.30, 0.06), (0.86, 0.15, 1.05 + i * 0.35), M_ACCENT, bevel=0.004, name=f"hdrglow{i}")


# ladder (back)
for i in range(8):
    cyl(0.02, 0.34, (0.55, 1.30, 0.55 + i * 0.28), M_STEEL, rot=(0, math.radians(90), 0), verts=8,
        bevel=0.002, name=f"rung{i}")
for x in (0.38, 0.72):
    box((0.05, 0.05, 2.30), (x, 1.30, 1.55), M_STEEL, bevel=0.005, name=f"rail{x}")

# status lights on top
for i, (x, y) in enumerate([(-0.45, -0.55), (0.0, -0.62), (0.45, -0.55)]):
    cyl(0.05, 0.10, (x, y, 2.62), M_ACCENT if i != 1 else M_YELLOW, verts=12, bevel=0.004, name=f"light{i}")

# nameplate
box((0.95, 0.04, 0.20), (0, -1.17, 2.05), M_FRAME, bevel=0.006, name="nameplate")
box((0.80, 0.02, 0.06), (0, -1.19, 2.05), M_ACCENT, bevel=0.003, name="nameplateglow")

# ------------------------------------------------------------------ join
meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
for o in bpy.context.scene.objects:
    o.select_set(o in meshes)
bpy.context.view_layer.objects.active = meshes[0]
bpy.ops.object.join()
obj = bpy.context.object
obj.name = "SM_SmelterHero"
bpy.ops.object.shade_smooth()
try:
    bpy.ops.object.shade_smooth_by_angle(angle=math.radians(38))
except Exception:
    pass

obj.data.calc_loop_triangles()
print("TRIS", len(obj.data.loop_triangles))

glb = os.path.join(OUT, "SM_SmelterHero.glb")
bpy.ops.object.select_all(action='DESELECT')
obj.select_set(True)
bpy.context.view_layer.objects.active = obj
bpy.ops.export_scene.gltf(filepath=glb, export_format='GLB', use_selection=True, export_apply=True, export_yup=True)
print("EXPORT", glb)

# ------------------------------------------------------------------ reference renders (white bg)


def setup_white_render():
    scene = bpy.context.scene
    scene.render.engine = 'BLENDER_EEVEE_NEXT'
    scene.render.resolution_x = 1024
    scene.render.resolution_y = 1024
    scene.render.film_transparent = False

    world = bpy.data.worlds.new("WhiteWorld")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0.55, 0.57, 0.60, 1)
    world.node_tree.nodes["Background"].inputs[1].default_value = 0.45
    scene.world = world

    for kind, loc, energy, size in [
        ('AREA', (4.5, -5.0, 5.5), 900, 4.0),
        ('AREA', (-5.0, -3.0, 3.0), 260, 4.0),
        ('AREA', (0.0, 5.5, 4.0), 380, 4.0),
    ]:
        bpy.ops.object.light_add(type=kind, location=loc)
        L = bpy.context.object
        L.data.energy = energy
        L.data.size = size
        d = Vector((0, 0, 1.6)) - Vector(loc)
        L.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()

    bpy.ops.mesh.primitive_plane_add(size=40, location=(0, 0, 0))
    ground = bpy.context.object
    gm = bpy.data.materials.new("WhiteGround")
    gm.use_nodes = True
    gm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.33, 0.34, 0.36, 1)
    gm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.65
    ground.data.materials.append(gm)

    scene.view_settings.view_transform = 'AgX'
    scene.view_settings.look = 'AgX - Medium High Contrast'

    cam_data = bpy.data.cameras.new("Cam")
    cam_data.lens = 70
    cam = bpy.data.objects.new("Cam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    return cam


def shoot(cam, loc, look, path):
    cam.location = loc
    d = Vector(look) - Vector(loc)
    cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
    bpy.context.scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    print("SHOT", path)


cam = setup_white_render()
C = (0, 0, 1.75)
shoot(cam, (0.0, -11.5, 2.2), (0, 0, 1.85), os.path.join(OUT, "SM_SmelterHero_front.png"))
shoot(cam, (11.5, 0.0, 2.2), (0, 0, 1.85), os.path.join(OUT, "SM_SmelterHero_side.png"))
shoot(cam, (0.0, 11.5, 2.2), (0, 0, 1.85), os.path.join(OUT, "SM_SmelterHero_back.png"))
shoot(cam, (8.2, -8.8, 5.4), (0, 0, 1.75), os.path.join(OUT, "SM_SmelterHero_hero.png"))
print("ALL DONE")



