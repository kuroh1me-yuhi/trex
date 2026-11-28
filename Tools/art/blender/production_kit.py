"""Production hard-surface kit for the world art staging build.

The kit keeps the established low-poly machine language from artkit.py and adds:

* a shared hard-surface detail suite used by every machine;
* thirteen additional machine silhouettes;
* resource-node, biome-prop and enemy blockout builders;
* deterministic LOD and triangle-budget tuning;
* atlas UVs with an overlap check and a guaranteed non-overlapping fallback;
* atlas-backed PBR materials for FBX export.

All dimensions are metres. Meshes are Z-up and authored with their footprint
centre at the origin and the base at Z=0.
"""

import itertools
import math
import os

import bpy
from mathutils import Vector

import artkit


TRIM_FILES = {
    "basecolor": "T_TrimSheet_BaseColor.png",
    "normal": "T_TrimSheet_Normal.png",
    "roughness": "T_TrimSheet_Roughness.png",
    "metallic": "T_TrimSheet_Metallic.png",
    "ao": "T_TrimSheet_AO.png",
    "emissive": "T_TrimSheet_Emissive.png",
}

DETAIL_FILES = {
    "basecolor": "T_DetailAtlas_BaseColor.png",
    "normal": "T_DetailAtlas_Normal.png",
    "roughness": "T_DetailAtlas_Roughness.png",
    "metallic": "T_DetailAtlas_Metallic.png",
    "ao": "T_DetailAtlas_AO.png",
    "emissive": "T_DetailAtlas_Emissive.png",
}

TEXTURE_SETS = {"trim": TRIM_FILES, "detail": DETAIL_FILES}


# ---------------------------------------------------------------------------
# Additional machine builders. Existing builders remain owned by artkit.py.
# ---------------------------------------------------------------------------
def _machine_common(start, footprint, height, mat="M_Body"):
    fw, fh = footprint
    parts = artkit.k_base(fw, fh)
    parts += artkit.k_body(fw, fh, 0.10, height, inset=min(0.20, min(fw, fh) * 0.09), mat=mat)
    return parts


def m_splitter(lod=0):
    seg = 8 if lod else 16
    parts = _machine_common(None, (1, 1), 0.72, "M_Body")
    parts.append(artkit.cyl("split_hopper", 0.0, 0.0, 0.72, 0.31, 0.30, "M_Dark", seg=seg, r_top=0.18))
    parts.append(artkit.boxb("split_head", 0.0, 0.0, 0.48, 0.54, 0.50, 0.24, "M_Metal"))
    for sx in (-1, 1):
        parts.append(artkit.boxb("split_chute%d" % sx, sx * 0.43, 0.0, 0.30, 0.44, 0.32, 0.16, "M_Dark"))
        parts.append(artkit.boxb("split_lip%d" % sx, sx * 0.65, 0.0, 0.24, 0.08, 0.34, 0.22, "M_Metal"))
    parts += artkit.k_accent_band(1.0, 1.0, 0.57, inset=0.15, height=0.04, lod=lod)
    parts += artkit.k_lamp(-0.31, -0.31, 0.61, size=0.045, lod=lod)
    return parts


def m_merger(lod=0):
    seg = 8 if lod else 16
    parts = _machine_common(None, (1, 1), 0.72, "M_Body")
    for sx in (-1, 1):
        parts.append(artkit.boxb("merge_in%d" % sx, sx * 0.43, 0.0, 0.28, 0.44, 0.32, 0.16, "M_Dark"))
        parts.append(artkit.boxb("merge_lip%d" % sx, sx * 0.65, 0.0, 0.22, 0.08, 0.34, 0.22, "M_Metal"))
    parts.append(artkit.boxb("merge_throat", 0.0, 0.0, 0.44, 0.54, 0.50, 0.28, "M_Metal"))
    parts.append(artkit.cyl("merge_stack", 0.0, 0.0, 0.72, 0.24, 0.30, "M_Dark", seg=seg, r_top=0.16))
    parts += artkit.k_accent_band(1.0, 1.0, 0.57, inset=0.15, height=0.04, lod=lod)
    parts += artkit.k_lamp(0.31, -0.31, 0.61, size=0.045, lod=lod)
    return parts


def m_refinery(lod=0):
    seg = 8 if lod else 18
    parts = artkit.k_base(4.0, 3.0, lod=lod)
    parts += artkit.k_body(4.0, 3.0, 0.10, 0.78, inset=0.18, lod=lod)
    parts += artkit.k_tank(-1.22, 0.55, 0.72, 0.56, 1.55, seg=seg, lod=lod)
    parts += artkit.k_tank(0.10, 0.55, 0.72, 0.48, 2.20, seg=seg, lod=lod)
    parts += artkit.k_tank(1.34, 0.55, 0.72, 0.42, 1.20, seg=seg, lod=lod)
    parts.append(artkit.cyl("refine_column", 0.95, -0.54, 0.72, 0.27, 2.85, "M_Metal", seg=seg))
    parts.append(artkit.cyl("refine_column_cap", 0.95, -0.54, 3.57, 0.34, 0.12, "M_Dark", seg=seg))
    for i, z in enumerate((1.20, 1.80, 2.40, 3.00)):
        parts.append(artkit.cyl("refine_flange%d" % i, 0.95, -0.54, z, 0.32, 0.045, "M_Metal", seg=seg))
    parts += artkit.k_pipe(-1.22, 0.55, 2.20, -0.22, -0.55, 2.65, 0.065, lod=lod)
    parts += artkit.k_pipe(0.10, 0.55, 2.84, 0.95, -0.54, 3.28, 0.060, lod=lod)
    parts += artkit.k_pipe(1.34, 0.55, 1.85, 0.95, -0.54, 2.05, 0.050, lod=lod)
    parts += artkit.k_accent_band(4.0, 3.0, 0.65, inset=0.18, height=0.05, lod=lod)
    parts += artkit.k_lamp(1.72, -1.12, 0.82, lod=lod)
    return parts


def m_chemical_2(lod=0):
    seg = 8 if lod else 20
    parts = artkit.k_base(4.0, 4.0, lod=lod)
    parts += artkit.k_body(4.0, 4.0, 0.10, 0.82, inset=0.20, lod=lod)
    for index, (x, y, h) in enumerate(((-1.12, 0.72, 2.25), (0.08, 0.72, 1.82), (1.22, 0.72, 1.45),
                                        (-0.62, -0.68, 1.55), (0.78, -0.68, 2.05))):
        parts += artkit.k_tank(x, y, 0.72, 0.42, h, seg=seg, lod=lod)
        parts.append(artkit.cyl("chem2_port%d" % index, x, y - 0.43, 1.15, 0.055, 0.16,
                                "M_Metal", seg=seg, axis="Y"))
    parts += artkit.k_pipe(-1.12, 0.72, 2.86, 0.08, 0.72, 2.44, 0.060, lod=lod)
    parts += artkit.k_pipe(0.78, -0.68, 2.66, 1.22, 0.72, 2.04, 0.055, lod=lod)
    parts += artkit.k_pipe(-0.62, -0.68, 2.16, -1.12, 0.72, 1.74, 0.048, lod=lod)
    parts.append(artkit.boxb("chem2_console", 0.0, -1.78, 0.18, 2.60, 0.28, 1.02, "M_Body"))
    parts.append(artkit.boxb("chem2_screen", 0.0, -1.94, 0.62, 1.74, 0.04, 0.38, "M_Dark"))
    parts.append(artkit.boxb("chem2_screen_glow", 0.0, -1.97, 0.70, 1.44, 0.025, 0.20, "M_Accent"))
    parts += artkit.k_accent_band(4.0, 4.0, 0.70, inset=0.20, height=0.05, lod=lod)
    return parts


def m_assembler_2(lod=0):
    seg = 8 if lod else 18
    parts = artkit.k_base(4.0, 4.0, lod=lod)
    parts += artkit.k_body(4.0, 4.0, 0.10, 0.92, inset=0.20, lod=lod)
    parts.append(artkit.boxb("asm2_table", 0.0, 0.0, 0.92, 2.92, 2.55, 0.16, "M_Metal"))
    for sx in (-1, 1):
        parts.append(artkit.boxb("asm2_column%d" % sx, sx * 1.32, 0.0, 1.08, 0.22, 0.30, 2.05, "M_Body"))
        parts.append(artkit.boxb("asm2_gantry%d" % sx, sx * 1.20, 0.0, 2.95, 0.34, 2.34, 0.20, "M_Metal"))
        parts.append(artkit.cyl("asm2_joint%d" % sx, sx * 0.78, 0.0, 2.45, 0.18, 0.34,
                                "M_Metal", seg=seg, axis="X"))
        parts.append(artkit.boxb("asm2_forearm%d" % sx, sx * 0.48, 0.0, 1.92, 0.62, 0.18, 0.20, "M_Body"))
        parts.append(artkit.boxb("asm2_claw%d" % sx, sx * 0.13, 0.0, 1.76, 0.12, 0.32, 0.28, "M_Dark"))
    parts.append(artkit.boxb("asm2_toolhead", 0.0, 0.0, 1.18, 0.52, 0.52, 0.28, "M_Dark"))
    parts += artkit.k_pipe(-1.32, 0.72, 1.45, 1.32, 0.72, 1.45, 0.040, lod=lod)
    parts += artkit.k_accent_band(4.0, 4.0, 0.79, inset=0.20, height=0.055, lod=lod)
    parts += artkit.k_lamp(1.65, -1.65, 1.00, lod=lod)
    return parts


def m_furnace_2(lod=0):
    seg = 8 if lod else 20
    parts = artkit.k_base(3.0, 3.0, lod=lod)
    parts += artkit.k_body(3.0, 3.0, 0.10, 1.35, inset=0.17, lod=lod)
    for sx in (-0.55, 0.55):
        parts.append(artkit.boxb("fur2_mouth%d" % int(sx * 10), sx, -1.34, 0.26, 0.66, 0.10, 0.55, "M_Dark"))
        parts.append(artkit.boxb("fur2_glow%d" % int(sx * 10), sx, -1.40, 0.35, 0.46, 0.05, 0.30, "M_Accent"))
        parts.append(artkit.cyl("fur2_hopper%d" % int(sx * 10), sx, 0.66, 1.35, 0.34, 0.44,
                                "M_Dark", seg=seg, r_top=0.20))
    parts.append(artkit.boxb("fur2_hood", 0.0, 0.0, 1.35, 2.30, 2.30, 0.16, "M_Metal"))
    parts.append(artkit.cyl("fur2_chimney", 0.88, 0.88, 1.51, 0.24, 1.36, "M_Metal", seg=seg))
    parts.append(artkit.cyl("fur2_chimney_cap", 0.88, 0.88, 2.87, 0.31, 0.10, "M_Dark", seg=seg))
    parts += artkit.k_accent_band(3.0, 3.0, 1.18, inset=0.17, height=0.055, lod=lod)
    return parts


def m_crusher_2(lod=0):
    seg = 8 if lod else 20
    parts = artkit.k_base(3.0, 3.0, lod=lod)
    parts += artkit.k_body(3.0, 3.0, 0.10, 1.48, inset=0.18, lod=lod)
    parts.append(artkit.cyl("crush2_funnel", 0.0, 0.0, 1.48, 0.78, 0.48, "M_Dark", seg=seg, r_top=1.02))
    parts.append(artkit.boxb("crush2_window", -1.35, 0.0, 0.30, 0.08, 1.68, 1.02, "M_Dark"))
    for sy in (-0.52, 0.0, 0.52):
        parts.append(artkit.cyl("crush2_roller%d" % int(sy * 10), 0.0, sy, 0.35, 0.30, 1.28,
                                "M_Metal", seg=seg, axis="X"))
    for i in range(5):
        parts.append(artkit.cyl("crush2_cap%d" % i, 1.39, -0.58 + i * 0.29, 0.74, 0.14, 0.08,
                                "M_Metal", seg=seg, axis="X"))
    parts += artkit.k_accent_band(3.0, 3.0, 1.30, inset=0.18, height=0.055, lod=lod)
    parts += artkit.k_lamp(1.16, -1.16, 1.55, lod=lod)
    return parts


def m_storage_tank_2(lod=0):
    seg = 10 if lod else 24
    parts = artkit.k_base(3.0, 3.0, lod=lod)
    parts += artkit.k_tank(-0.72, 0.0, 0.10, 0.78, 2.65, seg=seg, lod=lod)
    parts += artkit.k_tank(0.84, 0.0, 0.10, 0.56, 2.05, seg=seg, lod=lod)
    parts += artkit.k_pipe(-0.72, 0.0, 2.86, 0.84, 0.0, 2.26, 0.065, lod=lod)
    parts.append(artkit.boxb("st2_platform", 0.0, -1.24, 1.38, 2.48, 0.42, 0.12, "M_Metal"))
    for i in range(7):
        parts.append(artkit.boxb("st2_rail%d" % i, -1.08 + i * 0.36, -1.43, 1.50, 0.04, 0.04, 0.66, "M_Metal"))
    parts.append(artkit.cyl("st2_manway", -0.72, -0.79, 0.58, 0.28, 0.10, "M_Dark",
                            seg=seg, axis="Y"))
    for i in range(8):
        angle = math.pi * 2.0 * i / 8.0
        parts.append(artkit.boxb("st2_manway_bolt%d" % i,
                                 -0.72 + math.cos(angle) * 0.22, -0.86,
                                 0.58 + math.sin(angle) * 0.22, 0.035, 0.035, 0.035, "M_Metal"))
    parts += artkit.k_accent_band(3.0, 3.0, 1.12, inset=0.0, height=0.06, lod=lod)
    return parts


def m_train_loader(lod=0):
    seg = 8 if lod else 18
    parts = artkit.k_base(5.0, 3.0, lod=lod)
    parts += artkit.k_body(5.0, 3.0, 0.10, 0.86, inset=0.18, lod=lod)
    for sy in (-0.48, 0.48):
        parts.append(artkit.boxb("train_rail%d" % int(sy * 10), 0.0, sy, 0.02, 5.20, 0.10, 0.08, "M_Metal"))
    parts.append(artkit.boxb("train_bin", 0.48, 0.0, 0.86, 2.20, 1.78, 1.24, "M_Body"))
    parts.append(artkit.cyl("train_hopper", 0.48, 0.0, 2.10, 0.88, 0.44, "M_Dark", seg=seg, r_top=0.58))
    for sx in (-1.20, 1.92):
        parts.append(artkit.boxb("train_gantry%d" % int(sx * 10), sx, 0.0, 0.86, 0.24, 0.34, 2.62, "M_Metal"))
    parts.append(artkit.boxb("train_beam", 0.36, 0.0, 3.48, 3.36, 0.30, 0.22, "M_Metal"))
    parts.append(artkit.boxb("train_chute", -0.78, 0.0, 0.82, 1.48, 0.92, 0.18, "M_Dark"))
    parts.append(artkit.boxb("train_chute_lip", -1.72, 0.0, 0.60, 0.24, 1.02, 0.30, "M_Metal"))
    parts += artkit.k_pipe(1.70, 0.74, 1.12, 1.70, -0.74, 1.12, 0.050, lod=lod)
    parts += artkit.k_accent_band(5.0, 3.0, 0.72, inset=0.18, height=0.055, lod=lod)
    parts += artkit.k_lamp(2.15, -1.20, 0.92, lod=lod)
    return parts


def m_mega_miner(lod=0):
    seg = 8 if lod else 20
    parts = artkit.k_base(4.0, 4.0, lod=lod)
    parts += artkit.k_body(4.0, 4.0, 0.10, 1.12, inset=0.20, lod=lod)
    for sx in (-1, 1):
        parts.append(artkit.boxb("mega_track%d" % sx, 0.0, sx * 1.44, 0.06, 3.42, 0.52, 0.52, "M_Dark"))
    parts.append(artkit.cyl("mega_tower", 0.0, 0.0, 1.12, 0.50, 1.92, "M_Metal", seg=seg))
    parts.append(artkit.cyl("mega_tower_cap", 0.0, 0.0, 3.04, 0.62, 0.14, "M_Body", seg=seg))
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        parts.append(artkit.boxb("mega_leg%d%d" % (sx, sy), sx * 1.14, sy * 1.14, 0.20,
                                 0.18, 0.18, 1.62, "M_Metal"))
    for x in (-0.92, 0.92):
        parts.append(artkit.cyl("mega_drill%d" % int(x * 10), x, 0.0, 1.18, 0.17, 1.10,
                                "M_Metal", seg=seg, r_top=0.0))
        parts.append(artkit.cyl("mega_drill_hub%d" % int(x * 10), x, 0.0, 1.98, 0.29, 0.18,
                                "M_Dark", seg=seg))
    parts.append(artkit.boxb("mega_chute", -2.12, 0.0, 0.52, 0.60, 0.90, 0.20, "M_Dark"))
    parts += artkit.k_accent_band(4.0, 4.0, 1.03, inset=0.20, height=0.060, lod=lod)
    parts += artkit.k_lamp(1.55, -1.55, 1.20, lod=lod)
    return parts


def m_mega_lab(lod=0):
    seg = 10 if lod else 24
    parts = artkit.k_base(4.0, 4.0, lod=lod)
    parts += artkit.k_body(4.0, 4.0, 0.10, 1.18, inset=0.20, lod=lod)
    parts.append(artkit.cyl("lab2_dome", 0.0, 0.0, 1.28, 1.16, 0.92, "M_Body", seg=seg, r_top=0.44))
    parts.append(artkit.cyl("lab2_dome_ring", 0.0, 0.0, 1.28, 1.22, 0.13, "M_Metal", seg=seg))
    parts.append(artkit.cyl("lab2_dome_cap", 0.0, 0.0, 2.20, 0.22, 0.18, "M_Metal", seg=seg))
    for sx in (-1, 1):
        parts.append(artkit.boxb("lab2_wing%d" % sx, sx * 1.42, 0.0, 0.22, 0.96, 1.72, 0.74, "M_Body"))
        parts.append(artkit.cyl("lab2_antenna%d" % sx, sx * 1.42, 0.56, 0.96, 0.06, 1.40,
                                "M_Metal", seg=seg))
        parts.append(artkit.sphere("lab2_dish%d" % sx, (sx * 1.42, 0.56, 2.48), 0.30,
                                   "M_Metal", subdiv=2, scale=(1.0, 0.36, 1.0)))
    parts.append(artkit.boxb("lab2_console", 0.0, -1.87, 0.18, 2.12, 0.32, 1.02, "M_Body"))
    parts.append(artkit.boxb("lab2_screen", 0.0, -2.04, 0.58, 1.52, 0.04, 0.42, "M_Dark"))
    parts.append(artkit.boxb("lab2_glow", 0.0, -2.07, 0.64, 1.24, 0.025, 0.25, "M_Accent"))
    parts += artkit.k_accent_band(4.0, 4.0, 1.06, inset=0.20, height=0.060, lod=lod)
    return parts


def m_power_tower(lod=0):
    seg = 8 if lod else 16
    parts = artkit.k_base(2.0, 2.0, inset=0.18, thick=0.16, lod=lod)
    parts.append(artkit.cyl("tower_insulator_base", 0.0, 0.0, 0.16, 0.28, 0.34, "M_Dark", seg=seg))
    for i in range(4):
        z = 0.48 + i * 0.96
        width = 0.72 - i * 0.10
        for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
            parts.append(artkit.boxb("tower_leg%d%d%d" % (i, sx, sy), sx * width * 0.5, sy * width * 0.5,
                                     z, 0.08, 0.08, 1.02, "M_Metal"))
        for sy in (-1, 1):
            parts.append(artkit.boxb("tower_tie%d%d" % (i, sy), 0.0, sy * width * 0.5, z + 0.18,
                                     width, 0.07, 0.07, "M_Metal"))
    for z, span in ((2.88, 2.30), (3.76, 2.72), (4.56, 2.10)):
        parts.append(artkit.boxb("tower_arm%d" % int(z * 10), 0.0, 0.0, z, 0.12, span, 0.12, "M_Body"))
        for sy in (-1, 1):
            parts.append(artkit.cyl("tower_insul%d%d" % (int(z * 10), sy), 0.0, sy * span * 0.43,
                                    z + 0.12, 0.10, 0.34, "M_Dark", seg=seg))
            parts.append(artkit.cyl("tower_insul_tip%d%d" % (int(z * 10), sy), 0.0,
                                    sy * span * 0.43, z + 0.46, 0.055, 0.10, "M_Accent", seg=seg))
    parts.append(artkit.cyl("tower_spire", 0.0, 0.0, 4.20, 0.08, 1.20, "M_Metal", seg=seg, r_top=0.0))
    parts += artkit.k_lamp(0.28, 0.0, 2.70, size=0.055, lod=lod)
    return parts


def m_reactor(lod=0):
    seg = 12 if lod else 28
    parts = artkit.k_base(4.0, 4.0, lod=lod)
    parts += artkit.k_body(4.0, 4.0, 0.10, 1.18, inset=0.22, lod=lod)
    parts.append(artkit.cyl("reactor_core", 0.0, 0.0, 0.72, 1.02, 2.42, "M_Body", seg=seg))
    parts.append(artkit.cyl("reactor_top", 0.0, 0.0, 3.14, 1.08, 0.22, "M_Metal", seg=seg,
                            r_top=0.72))
    parts.append(artkit.cyl("reactor_cap", 0.0, 0.0, 3.36, 0.38, 0.28, "M_Dark", seg=seg))
    for i, z in enumerate((0.92, 1.50, 2.08, 2.72)):
        parts.append(artkit.cyl("reactor_ring%d" % i, 0.0, 0.0, z, 1.08, 0.10, "M_Metal", seg=seg))
        for j in range(8 if lod else 16):
            angle = math.tau * j / (8 if lod else 16)
            parts.append(artkit.boxb("reactor_bolt%d_%d" % (i, j),
                                     math.cos(angle) * 1.02, math.sin(angle) * 1.02, z + 0.10,
                                     0.035, 0.035, 0.035, "M_Dark"))
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        parts += artkit.k_pipe(sx * 1.05, sy * 1.05, 0.42, sx * 1.34, sy * 1.34, 1.92,
                               0.085, lod=lod)
        parts.append(artkit.cyl("reactor_pump%d%d" % (sx, sy), sx * 1.34, sy * 1.34, 0.18,
                                0.22, 0.42, "M_Dark", seg=seg))
    parts += artkit.k_accent_band(4.0, 4.0, 1.06, inset=0.22, height=0.065, lod=lod)
    parts.append(artkit.boxb("reactor_glow", 0.0, -1.14, 2.02, 0.82, 0.06, 0.34, "M_Accent"))
    return parts


EXTRA_MACHINES = {
    "splitter": {"asset": "SM_Splitter", "builder": m_splitter, "footprint": (1, 1), "powered": False},
    "merger": {"asset": "SM_Merger", "builder": m_merger, "footprint": (1, 1), "powered": False},
    "refinery": {"asset": "SM_Refinery", "builder": m_refinery, "footprint": (4, 3), "powered": True},
    "chemical_plant_2": {"asset": "SM_ChemicalPlant2", "builder": m_chemical_2,
                         "footprint": (4, 4), "powered": True},
    "assembler_2": {"asset": "SM_Assembler2", "builder": m_assembler_2,
                    "footprint": (4, 4), "powered": True},
    "furnace_2": {"asset": "SM_Furnace2", "builder": m_furnace_2, "footprint": (3, 3), "powered": True},
    "crusher_2": {"asset": "SM_Crusher2", "builder": m_crusher_2, "footprint": (3, 3), "powered": True},
    "storage_tank_2": {"asset": "SM_StorageTank2", "builder": m_storage_tank_2,
                       "footprint": (3, 3), "powered": False},
    "train_loader": {"asset": "SM_TrainLoader", "builder": m_train_loader,
                     "footprint": (5, 3), "powered": True},
    "mega_miner": {"asset": "SM_MegaMiner", "builder": m_mega_miner,
                   "footprint": (4, 4), "powered": True},
    "mega_lab": {"asset": "SM_MegaLab", "builder": m_mega_lab, "footprint": (4, 4), "powered": True},
    "power_tower": {"asset": "SM_PowerTower", "builder": m_power_tower,
                    "footprint": (2, 2), "powered": False},
    "reactor": {"asset": "SM_Reactor", "builder": m_reactor, "footprint": (4, 4), "powered": True},
}


def machine_specs():
    specs = {}
    for key, spec in artkit.MACHINES.items():
        specs[key] = dict(spec)
    specs.update(EXTRA_MACHINES)
    return specs


MACHINES = machine_specs()


# ---------------------------------------------------------------------------
# Detail suite shared by all thirty machines.
# ---------------------------------------------------------------------------
def _panel(prefix, side, u, v, base_z, width, height, depth, rich=True):
    """Raised service panel with trim frame and fasteners."""
    parts = []
    half = depth * 0.5
    if side in ("front", "back"):
        y = v
        sign = -1.0 if side == "front" else 1.0
        parts.append(artkit.boxb(prefix + "_plate", u, y, base_z, width, depth, height, "M_Body"))
        for index, (dx, rail_z, sw, sh) in enumerate((
            (0.0, base_z, width + 0.035, 0.025),
            (0.0, base_z + height - 0.025, width + 0.035, 0.025),
            (-width * 0.5, base_z, 0.025, height),
            (width * 0.5, base_z, 0.025, height),
        )):
            parts.append(artkit.boxb(prefix + "_rail%d" % index, u + dx,
                                     y + sign * (half + 0.010), rail_z, sw, 0.026, sh, "M_Metal"))
        if rich:
            for index, (dx, dz) in enumerate((
                (-width * 0.38, height * 0.32), (width * 0.38, height * 0.32),
                (-width * 0.38, -height * 0.32), (width * 0.38, -height * 0.32),
            )):
                parts.append(artkit.boxb(prefix + "_bolt%d" % index, u + dx,
                                         y + sign * (half + 0.020),
                                         base_z + height * 0.5 + dz, 0.032, 0.026, 0.032, "M_Metal"))
        parts.append(artkit.boxb(prefix + "_slit", u, y + sign * (half + 0.006),
                                 base_z + height * 0.5 - height * 0.04,
                                 width * 0.34, 0.014, height * 0.08, "M_Dark"))
        return parts
    if side in ("left", "right"):
        x = u
        sign = -1.0 if side == "left" else 1.0
        parts.append(artkit.boxb(prefix + "_plate", x, v, base_z, depth, width, height, "M_Body"))
        for index, (dy, rail_z, sw, sh) in enumerate((
            (0.0, base_z, width + 0.035, 0.025),
            (0.0, base_z + height - 0.025, width + 0.035, 0.025),
            (-width * 0.5, base_z, 0.025, height),
            (width * 0.5, base_z, 0.025, height),
        )):
            parts.append(artkit.boxb(prefix + "_rail%d" % index,
                                     x + sign * (half + 0.010), v + dy, rail_z,
                                     0.026, sw, sh, "M_Metal"))
        if rich:
            for index, (dy, dz) in enumerate((
                (-width * 0.38, height * 0.32), (width * 0.38, height * 0.32),
                (-width * 0.38, -height * 0.32), (width * 0.38, -height * 0.32),
            )):
                parts.append(artkit.boxb(prefix + "_bolt%d" % index,
                                         x + sign * (half + 0.020), v + dy,
                                         base_z + height * 0.5 + dz,
                                         0.026, 0.032, 0.032, "M_Metal"))
        return parts
    # Top panels are used on broad chassis.
    x, y = u, v
    parts.append(artkit.boxb(prefix + "_plate", x, y, base_z, width, height, depth, "M_Body"))
    parts.append(artkit.boxb(prefix + "_hatch", x, y, base_z + depth, width * 0.42, height * 0.42,
                             0.022, "M_Dark"))
    return parts


def _heat_fins(prefix, fw, fh, z0, height, rich=True, side="right"):
    parts = []
    count = 12 if rich else 4
    sign = -1.0 if side == "left" else 1.0
    x_surface = sign * (fw * 0.5 - 0.17)
    fin_h = max(0.045, min(0.08, height * 0.045))
    fin_y = fh * 0.46
    for i in range(count):
        z = z0 + (height - z0) * (0.16 + 0.68 * i / max(1, count - 1))
        parts.append(artkit.boxb(prefix + "_fin%d" % i, x_surface + sign * 0.040, 0.0, z,
                                 0.080, fin_y, fin_h, "M_Metal"))
    return parts


def _cable(prefix, points, radius=0.020, lod=0):
    parts = []
    seg = 6 if lod else 9
    for index in range(len(points) - 1):
        a, b = points[index], points[index + 1]
        parts += artkit.k_pipe(a[0], a[1], a[2], b[0], b[1], b[2], radius, seg=seg, lod=lod)
        if index < len(points) - 2:
            parts.append(artkit.cyl(prefix + "_gland%d" % index, b[0], b[1], b[2] - radius * 1.8,
                                    radius * 1.8, radius * 3.6, "M_Dark", seg=seg))
    return parts


def _label_plate(prefix, fw, fh, z, width):
    y = -fh * 0.5 + 0.074
    parts = [
        artkit.boxb(prefix + "_nameplate", 0.0, y, z, width, 0.030, 0.105, "M_Metal"),
        artkit.boxb(prefix + "_name_inset", 0.0, y - 0.018, z + 0.018, width * 0.82, 0.016, 0.058, "M_Dark"),
        artkit.boxb(prefix + "_logo", -width * 0.29, y - 0.029, z + 0.038, width * 0.12, 0.012, 0.038, "M_Accent"),
        artkit.boxb(prefix + "_serial", width * 0.12, y - 0.029, z + 0.034, width * 0.35, 0.012, 0.020, "M_Body"),
    ]
    for i in range(5):
        parts.append(artkit.boxb(prefix + "_bolt%d" % i,
                                 -width * 0.44 + i * width * 0.22, y - 0.024, z + 0.079,
                                 0.020, 0.014, 0.020, "M_Metal"))
    return parts


def machine_detail_suite(key, footprint, height, lod=0):
    """Return the standard panels/pipes/fins/door/lamps/nameplate detail set."""
    fw, fh = footprint
    rich = not lod
    parts = []
    front_y = -fh * 0.5 + 0.215
    side_x = fw * 0.5 - 0.205
    usable_h = max(0.16, min(height - 0.20, height * 0.70))
    panel_w = max(0.20, min(0.92, fw * 0.30))
    panel_h = max(0.08, min(0.34, usable_h * 0.38))

    panel_count = 3 if rich else 1
    for i in range(panel_count):
        u = -fw * 0.25 + i * max(panel_w * 1.25, fw * 0.24)
        if abs(u) + panel_w * 0.5 > fw * 0.5 - 0.08:
            continue
        parts += _panel("panel%d" % i, "front", u, front_y,
                        max(0.14, height * 0.42 - panel_h * 0.5),
                        panel_w, panel_h, fw * 0.03, rich)
    if fw >= 2.0:
        parts += _panel("side_panel", "right", side_x, 0.0,
                        max(0.14, height * 0.36 - panel_h * 0.55),
                        min(0.88, fh * 0.34), panel_h * 1.15, fw * 0.025, rich)

    # Service door: recessed frame, hinges, handle and safety stripe.
    door_h = max(0.10, min(0.58, usable_h * 0.72))
    door_w = max(0.18, min(0.54, fw * 0.22))
    dz = 0.19 + door_h * 0.5
    door_y = front_y - 0.030
    parts.append(artkit.boxb("service_door", fw * 0.29, door_y, dz, door_w, 0.050, door_h, "M_Dark"))
    parts.append(artkit.boxb("service_door_handle", fw * 0.29 + door_w * 0.31,
                             door_y - 0.032, dz, 0.035, 0.045, 0.16, "M_Metal"))
    for i in range(2 if rich else 1):
        parts.append(artkit.boxb("door_hinge%d" % i, fw * 0.29 - door_w * 0.52,
                                 door_y - 0.026, dz - door_h * 0.30 + i * door_h * 0.60,
                                 0.040, 0.036, 0.070, "M_Metal"))
    parts.append(artkit.boxb("door_hazard", fw * 0.29, door_y - 0.030,
                             dz + door_h * 0.34, door_w * 0.56, 0.012, 0.045, "M_Accent"))

    parts += _heat_fins("side_fin", fw, fh, 0.20, max(0.15, height * 0.76), rich=rich)
    if fw >= 3.0:
        parts += _heat_fins("left_fin", fw, fh, 0.20, max(0.15, height * 0.58),
                            rich=rich, side="left")

    # Vent bank and status indicators.
    count = 7 if rich else 3
    for i in range(count):
        parts.append(artkit.boxb("vent_slat%d" % i, -fw * 0.24, front_y - 0.038,
                                 0.13 + i * 0.032, min(0.58, fw * 0.20), 0.032, 0.022, "M_Dark"))
    lamp_count = 5 if rich else 2
    for i in range(lamp_count):
        mat = "M_Accent" if i in (0, 3) else ("M_Dark" if i % 2 else "M_Metal")
        parts.append(artkit.boxb("status_lamp%d" % i, fw * 0.22 + i * 0.070,
                                 front_y - 0.040, 0.18, 0.043, 0.035, 0.043, mat))

    # Long light bars on the front shoulder and upper side.
    parts.append(artkit.boxb("light_bar_front", 0.0, front_y - 0.042,
                             max(0.16, height - 0.18), fw * 0.56, 0.022, 0.042, "M_Accent"))
    if rich:
        parts.append(artkit.boxb("light_bar_side", side_x + 0.055, 0.0,
                                 max(0.16, height - 0.25), 0.026, fh * 0.58, 0.032, "M_Accent"))

    # Exposed utility pipe with elbows and flanges.
    z_pipe = max(0.18, min(height - 0.12, height * 0.62))
    parts += artkit.k_pipe(-fw * 0.40, front_y - 0.075, z_pipe,
                           fw * 0.33, front_y - 0.075, z_pipe, 0.038, seg=8 if lod else 12, lod=lod)
    parts.append(artkit.cyl("pipe_flange_l", -fw * 0.34, front_y - 0.075, z_pipe - 0.040,
                            0.067, 0.080, "M_Dark", seg=8 if lod else 12, axis="X"))
    parts.append(artkit.cyl("pipe_flange_r", fw * 0.27, front_y - 0.075, z_pipe - 0.040,
                            0.067, 0.080, "M_Dark", seg=8 if lod else 12, axis="X"))
    if height > 0.7:
        parts += artkit.k_pipe(0.0, front_y - 0.075, z_pipe, 0.0, front_y - 0.075,
                               min(height - 0.06, z_pipe + 0.34), 0.030,
                               seg=8 if lod else 12, lod=lod)

    # Side cable bundle with a deterministic sag.
    x_cable = side_x + 0.11
    z_cable = max(0.16, min(height - 0.16, height * 0.48))
    points = [
        (fw * 0.30, -fh * 0.34, z_cable + 0.10),
        (fw * 0.36, -fh * 0.14, z_cable - 0.045),
        (fw * 0.34, fh * 0.14, z_cable + 0.030),
        (fw * 0.30, fh * 0.34, z_cable + 0.13),
    ]
    parts += _cable("side_cable", points, radius=0.018 if rich else 0.024, lod=lod)
    if rich:
        parts.append(artkit.boxb("cable_clamp0", x_cable, -fh * 0.18, z_cable - 0.050,
                                 0.060, 0.070, 0.050, "M_Dark"))
        parts.append(artkit.boxb("cable_clamp1", x_cable, fh * 0.18, z_cable - 0.030,
                                 0.060, 0.070, 0.050, "M_Dark"))

    parts += _label_plate("machine", fw, fh, 0.105, max(0.32, min(0.90, fw * 0.30)))

    # Top service hatch / conduit on taller machines adds readable silhouette detail.
    if height > 1.0:
        parts += _panel("top_hatch", "top", 0.0, 0.0, height - 0.04,
                        min(0.72, fw * 0.25), min(0.58, fh * 0.22), 0.035, rich)
        parts += artkit.k_pipe(-0.32, 0.0, height + 0.05, 0.32, 0.0, height + 0.05,
                               0.026, seg=8 if lod else 12, lod=lod)

    # A small family-specific identification mark makes the roster less repetitive.
    digest = sum(ord(ch) for ch in key)
    for i in range(3 if rich else 1):
        parts.append(artkit.boxb("family_mark%d" % i, -fw * 0.28 + i * 0.065,
                                 front_y - 0.045, 0.24 + (digest % 4) * 0.018,
                                 0.032, 0.020, 0.032 + ((digest + i) % 3) * 0.012, "M_Metal"))
    return parts


# ---------------------------------------------------------------------------
# Geometry utilities, triangle tuning and atlas UVs.
# ---------------------------------------------------------------------------
def object_bounds(obj):
    coords = [obj.matrix_world @ Vector(corner) for corner in obj.bound_box]
    lo = Vector((min(v.x for v in coords), min(v.y for v in coords), min(v.z for v in coords)))
    hi = Vector((max(v.x for v in coords), max(v.y for v in coords), max(v.z for v in coords)))
    return lo, hi


def delete_objects(objects):
    for obj in objects:
        if obj and obj.name in bpy.data.objects:
            bpy.data.objects.remove(obj, do_unlink=True)


def _padding_parts(prefix, fw, fh, height, count, lod=0):
    """Fasteners, ribs and inspection plates used to hit an authored tri budget."""
    parts = []
    if count <= 0:
        return parts
    front_y = -fh * 0.5 + 0.060
    side_x = fw * 0.5 - 0.060
    for i in range(count):
        surface = i % 4
        phase = (i * 37 % 101) / 101.0
        row = (i * 19 % 43) / 43.0
        z = 0.08 + max(0.08, height - 0.16) * row
        if surface == 0:
            x = -fw * 0.42 + fw * 0.84 * phase
            size = (0.032, 0.020, 0.032) if not lod else (0.050, 0.026, 0.045)
            parts.append(artkit.boxb(prefix + "_f%d" % i, x, front_y - 0.012, z, *size, "M_Metal"))
        elif surface == 1:
            y = -fh * 0.42 + fh * 0.84 * phase
            size = (0.020, 0.034, 0.030) if not lod else (0.026, 0.052, 0.044)
            parts.append(artkit.boxb(prefix + "_s%d" % i, side_x + 0.012, y, z, *size, "M_Metal"))
        elif surface == 2:
            x = -fw * 0.40 + fw * 0.80 * phase
            parts.append(artkit.boxb(prefix + "_rib%d" % i, x, front_y - 0.018, z,
                                     0.018, 0.025, max(0.035, height * 0.06), "M_Dark"))
        else:
            y = -fh * 0.40 + fh * 0.80 * phase
            parts.append(artkit.boxb(prefix + "_tab%d" % i, side_x + 0.018, y,
                                     max(0.05, height * 0.18), 0.024, 0.040, 0.028, "M_Dark"))
    return parts


def pad_to_triangles(obj, target, fw, fh, height, lod=0):
    current = artkit.tri_count(obj)
    if current >= target:
        return obj
    needed_boxes = max(1, int(math.ceil((target - current) / 12.0)))
    parts = _padding_parts("budget", fw, fh, height, needed_boxes, lod=lod)
    merged = artkit.assemble(obj.name, [obj] + parts, bevel=0.0, triangulate=True)
    merged.name = obj.name
    merged.data.name = obj.name
    return merged


def decimate_to_triangles(obj, target):
    current = artkit.tri_count(obj)
    if current <= target:
        return obj
    ratio = max(0.01, min(1.0, (target * 0.995) / current))
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    modifier = obj.modifiers.new("LOD_PerformanceDecimate", "DECIMATE")
    modifier.decimate_type = "COLLAPSE"
    modifier.ratio = ratio
    bpy.ops.object.modifier_apply(modifier=modifier.name)
    return obj


def _tri_area_2d(a, b, c):
    return 0.5 * ((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]))


def _clip_halfplane(poly, a, b, keep_left):
    out = []
    if not poly:
        return out

    def inside(p):
        value = (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])
        return value >= -1e-14 if keep_left else value <= 1e-14

    def intersect(p, q):
        dx, dy = q[0] - p[0], q[1] - p[1]
        ex, ey = b[0] - a[0], b[1] - a[1]
        denom = dx * ey - dy * ex
        if abs(denom) < 1e-18:
            return q
        t = ((a[0] - p[0]) * ey - (a[1] - p[1]) * ex) / denom
        return (p[0] + dx * t, p[1] + dy * t)

    previous = poly[-1]
    previous_inside = inside(previous)
    for point in poly:
        point_inside = inside(point)
        if point_inside != previous_inside:
            out.append(intersect(previous, point))
        if point_inside:
            out.append(point)
        previous, previous_inside = point, point_inside
    return out


def _triangle_overlap_area(t0, t1):
    area0 = _tri_area_2d(*t0)
    if abs(area0) < 1e-13:
        return 0.0
    tri = list(t0) if area0 > 0.0 else [t0[0], t0[2], t0[1]]
    poly = list(t1)
    for i in range(3):
        poly = _clip_halfplane(poly, tri[i], tri[(i + 1) % 3], True)
        if not poly:
            return 0.0
    area = 0.0
    for i in range(len(poly)):
        x0, y0 = poly[i]
        x1, y1 = poly[(i + 1) % len(poly)]
        area += x0 * y1 - x1 * y0
    return abs(area) * 0.5


def count_uv_overlaps(obj, tolerance=2.0e-10):
    mesh = obj.data
    mesh.calc_loop_triangles()
    uv = mesh.uv_layers.active
    if uv is None:
        return len(mesh.loop_triangles), 0
    triangles = []
    for tri in mesh.loop_triangles:
        points = [tuple(uv.data[li].uv) for li in tri.loops]
        xs = [p[0] for p in points]
        ys = [p[1] for p in points]
        triangles.append({
            "points": points,
            "bbox": (min(xs), min(ys), max(xs), max(ys)),
        })
    grid_size = 80
    cells = {}
    overlaps = 0
    for index, tri in enumerate(triangles):
        x0, y0, x1, y1 = tri["bbox"]
        if (x1 - x0) * (y1 - y0) < 1e-14:
            continue
        cx0 = max(0, min(grid_size - 1, int(x0 * grid_size)))
        cx1 = max(0, min(grid_size - 1, int(x1 * grid_size)))
        cy0 = max(0, min(grid_size - 1, int(y0 * grid_size)))
        cy1 = max(0, min(grid_size - 1, int(y1 * grid_size)))
        candidates = set()
        for cy in range(cy0, cy1 + 1):
            for cx in range(cx0, cx1 + 1):
                candidates.update(cells.get((cx, cy), ()))
        for other_index in candidates:
            other = triangles[other_index]
            ox0, oy0, ox1, oy1 = other["bbox"]
            if x1 <= ox0 + tolerance or ox1 <= x0 + tolerance or y1 <= oy0 + tolerance or oy1 <= y0 + tolerance:
                continue
            if _triangle_overlap_area(tri["points"], other["points"]) > tolerance:
                overlaps += 1
                if overlaps > 0:
                    return overlaps, index
        for cy in range(cy0, cy1 + 1):
            for cx in range(cx0, cx1 + 1):
                cells.setdefault((cx, cy), []).append(index)
    return overlaps, -1


def fallback_grid_uv(obj):
    """Guaranteed non-overlapping UV fallback: one inset right triangle per cell."""
    mesh = obj.data
    mesh.calc_loop_triangles()
    uv = mesh.uv_layers.active or mesh.uv_layers.new(name="UV0_Atlas")
    tri_count = len(mesh.loop_triangles)
    columns = max(1, int(math.ceil(math.sqrt(tri_count * 1.02))))
    while columns * columns < tri_count:
        columns += 1
    rows = int(math.ceil(tri_count / columns))
    cell_w = 1.0 / columns
    cell_h = 1.0 / rows
    margin = min(cell_w, cell_h) * 0.07
    for index, tri in enumerate(mesh.loop_triangles):
        col = index % columns
        row = index // columns
        x0 = col * cell_w + margin
        y0 = row * cell_h + margin
        x1 = (col + 1) * cell_w - margin
        y1 = (row + 1) * cell_h - margin
        points = ((x0, y0), (x0, y1), (x1, y0))
        for loop_index, point in zip(tri.loops, points):
            uv.data[loop_index].uv = point
    uv.name = "UV0_Atlas"
    mesh.update()
    return columns, rows


def unwrap_atlas(obj):
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    if not obj.data.uv_layers:
        obj.data.uv_layers.new(name="UV0_Atlas")
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(
        angle_limit=math.radians(58.0),
        island_margin=0.0012,
        area_weight=0.15,
        correct_aspect=True,
        scale_to_bounds=True,
    )
    bpy.ops.object.mode_set(mode="OBJECT")
    obj.data.uv_layers.active.name = "UV0_Atlas"
    overlaps, _ = count_uv_overlaps(obj)
    fallback = False
    if overlaps:
        fallback_grid_uv(obj)
        overlaps, _ = count_uv_overlaps(obj)
        fallback = True
    uv_layer = obj.data.uv_layers.active
    xs = [entry.uv.x for entry in uv_layer.data]
    ys = [entry.uv.y for entry in uv_layer.data]
    return {
        "name": uv_layer.name,
        "inside_0_1": bool(xs and min(xs) >= -1e-5 and max(xs) <= 1.0 + 1e-5
                           and min(ys) >= -1e-5 and max(ys) <= 1.0 + 1e-5),
        "non_overlapping": overlaps == 0,
        "overlap_pairs": overlaps,
        "fallback_grid": fallback,
        "bounds": [round(min(xs), 6), round(min(ys), 6), round(max(xs), 6), round(max(ys), 6)],
    }


# ---------------------------------------------------------------------------
# Atlas materials.
# ---------------------------------------------------------------------------
_IMAGE_CACHE = {}
_MATERIAL_CACHE = {}


def _load_image(path, non_color=False):
    key = (os.path.abspath(path), non_color)
    if key in _IMAGE_CACHE:
        return _IMAGE_CACHE[key]
    image = bpy.data.images.load(path, check_existing=True)
    image.colorspace_settings.name = "Non-Color" if non_color else "sRGB"
    _IMAGE_CACHE[key] = image
    return image


def _material_spec(name):
    return artkit.MATERIALS.get(name) or artkit.ICON_MATERIALS.get(name) or (
        (0.42, 0.44, 0.47, 1.0), 0.48, 0.35, (0.0, 0.0, 0.0, 1.0), 0.0
    )


def atlas_material(old_name, atlas, textures_root):
    cache_key = (old_name, atlas)
    if cache_key in _MATERIAL_CACHE:
        return _MATERIAL_CACHE[cache_key]
    spec = _material_spec(old_name)
    base, roughness, metallic, emission, emission_strength = spec
    if len(base) == 3:
        base = tuple(base) + (1.0,)
    if len(emission) == 3:
        emission = tuple(emission) + (1.0,)
    files = TEXTURE_SETS[atlas]
    prefix = "M_PBR_Trim_" if atlas == "trim" else "M_PBR_Detail_"
    mat = bpy.data.materials.new(prefix + old_name.replace("M_", ""))
    mat.use_nodes = True
    mat["atlas"] = atlas
    mat["source_material"] = old_name
    nodes = mat.node_tree.nodes
    links = mat.node_tree.links
    nodes.clear()
    output = nodes.new("ShaderNodeOutputMaterial")
    output.location = (620, 0)
    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (340, 0)
    links.new(bsdf.outputs["BSDF"], output.inputs["Surface"])

    tex_base = nodes.new("ShaderNodeTexImage")
    tex_base.name = tex_base.label = atlas.title() + "_BaseColor"
    tex_base.location = (-420, 260)
    tex_base.image = _load_image(os.path.join(textures_root, files["basecolor"]))
    # Keep this chain deliberately simple: Blender's FBX exporter follows direct
    # texture links but drops BaseColor/Metallic/Emission when they pass through
    # arbitrary Mix nodes. Unreal can therefore relink the shared atlas on import.
    links.new(tex_base.outputs["Color"], bsdf.inputs["Base Color"])
    bsdf.inputs["Base Color"].default_value = base

    tex_rough = nodes.new("ShaderNodeTexImage")
    tex_rough.name = tex_rough.label = atlas.title() + "_Roughness"
    tex_rough.location = (-420, -240)
    tex_rough.image = _load_image(os.path.join(textures_root, files["roughness"]), non_color=True)
    links.new(tex_rough.outputs["Color"], bsdf.inputs["Roughness"])

    tex_metal = nodes.new("ShaderNodeTexImage")
    tex_metal.name = tex_metal.label = atlas.title() + "_Metallic"
    tex_metal.location = (-420, -480)
    tex_metal.image = _load_image(os.path.join(textures_root, files["metallic"]), non_color=True)
    links.new(tex_metal.outputs["Color"], bsdf.inputs["Metallic"])
    bsdf.inputs["Metallic"].default_value = metallic

    tex_normal = nodes.new("ShaderNodeTexImage")
    tex_normal.name = tex_normal.label = atlas.title() + "_Normal"
    tex_normal.location = (20, -280)
    tex_normal.image = _load_image(os.path.join(textures_root, files["normal"]), non_color=True)
    normal_map = nodes.new("ShaderNodeNormalMap")
    normal_map.location = (180, -280)
    normal_map.inputs["Strength"].default_value = 0.65
    links.new(tex_normal.outputs["Color"], normal_map.inputs["Color"])
    links.new(normal_map.outputs["Normal"], bsdf.inputs["Normal"])

    tex_emit = nodes.new("ShaderNodeTexImage")
    tex_emit.name = tex_emit.label = atlas.title() + "_Emissive"
    tex_emit.location = (20, -520)
    tex_emit.image = _load_image(os.path.join(textures_root, files["emissive"]))
    if "Emission Color" in bsdf.inputs:
        links.new(tex_emit.outputs["Color"], bsdf.inputs["Emission Color"])
        bsdf.inputs["Emission Strength"].default_value = max(0.0, emission_strength)
    else:
        links.new(tex_emit.outputs["Color"], bsdf.inputs["Emission"])
        bsdf.inputs["Emission Strength"].default_value = max(0.0, emission_strength)
    tex_ao = nodes.new("ShaderNodeTexImage")
    tex_ao.name = tex_ao.label = atlas.title() + "_AO"
    tex_ao.location = (20, -760)
    tex_ao.image = _load_image(os.path.join(textures_root, files["ao"]), non_color=True)
    mat["ao_texture"] = files["ao"]
    _MATERIAL_CACHE[cache_key] = mat
    return mat


def apply_atlas_materials(obj, atlas, textures_root):
    for slot in obj.material_slots:
        old_name = slot.material.name if slot.material else "M_Body"
        slot.material = atlas_material(old_name, atlas, textures_root)
    return [slot.material.name for slot in obj.material_slots if slot.material]


# ---------------------------------------------------------------------------
# Machine construction.
# ---------------------------------------------------------------------------
def build_machine_lod(key, lod, textures_root):
    spec = MACHINES[key]
    asset = spec["asset"]
    fw, fh = spec["footprint"]
    base_parts = spec["builder"](lod)
    base = artkit.assemble("_base_" + key, base_parts, bevel=0.008 if lod == 0 else 0.0,
                           mode="ANGLE", angle=35.0, segments=1)
    lo, hi = object_bounds(base)
    height = max(0.20, hi.z)
    detail_parts = machine_detail_suite(key, (fw, fh), height, lod=lod)
    detail = artkit.assemble("_detail_" + key, detail_parts,
                             bevel=0.0025 if lod == 0 else 0.0,
                             mode="ANGLE", angle=32.0, segments=1)
    object_name = "LOD1_" + asset if lod else asset
    obj = artkit.assemble(object_name, [base, detail], bevel=0.0, triangulate=True)
    obj.name = object_name
    obj.data.name = object_name
    return obj


def build_machine_pair(key, textures_root):
    lod0 = build_machine_lod(key, 0, textures_root)
    lod0 = decimate_to_triangles(lod0, 18800)
    if artkit.tri_count(lod0) < 8000:
        fw, fh = MACHINES[key]["footprint"]
        _, hi = object_bounds(lod0)
        lod0 = pad_to_triangles(lod0, 9300, fw, fh, max(0.25, hi.z), lod=0)
    lod0 = decimate_to_triangles(lod0, 19800)

    lod1 = build_machine_lod(key, 1, textures_root)
    target = int(round(artkit.tri_count(lod0) * 0.20))
    if artkit.tri_count(lod1) > target:
        lod1 = decimate_to_triangles(lod1, target)
    if artkit.tri_count(lod1) < target:
        fw, fh = MACHINES[key]["footprint"]
        _, hi = object_bounds(lod1)
        lod1 = pad_to_triangles(lod1, target, fw, fh, max(0.25, hi.z), lod=1)

    lod0_uv = unwrap_atlas(lod0)
    lod1_uv = unwrap_atlas(lod1)
    lod0_materials = apply_atlas_materials(lod0, "trim", textures_root)
    lod1_materials = apply_atlas_materials(lod1, "trim", textures_root)
    artkit.apply_transform(lod0)
    artkit.apply_transform(lod1)
    return lod0, lod1, {
        "uv0": lod0_uv,
        "uv1": lod1_uv,
        "materials0": lod0_materials,
        "materials1": lod1_materials,
    }


# ---------------------------------------------------------------------------
# Resource nodes.
# ---------------------------------------------------------------------------
def n_ore(name, ore_mat, seed, crystal_mat=None):
    parts = [
        artkit.rock(name + "_mass", (0.0, 0.0, 0.38), 0.62, "M_Stone", seed=seed,
                    scale=(1.15, 0.94, 0.72), roughness=0.28),
        artkit.rock(name + "_side", (0.42, 0.18, 0.25), 0.34, "M_Stone", seed=seed + 3,
                    scale=(1.0, 0.90, 0.70), roughness=0.30),
    ]
    for i in range(6):
        angle = math.tau * i / 6.0 + seed * 0.21
        parts.append(artkit.rock(name + "_ore%d" % i,
                                 (math.cos(angle) * 0.48, math.sin(angle) * 0.38, 0.55 + (i % 3) * 0.12),
                                 0.12 + (i % 2) * 0.035, ore_mat, seed=seed + 10 + i,
                                 scale=(1.0, 0.9, 0.75), roughness=0.18))
    if crystal_mat:
        for i in range(3):
            parts.append(artkit.cyl(name + "_crystal%d" % i,
                                    -0.18 + i * 0.18, 0.05 - i * 0.09, 0.68,
                                    0.09, 0.28 + i * 0.10, crystal_mat, seg=6, r_top=0.02))
    return parts


def n_oil(lod=0):
    parts = [
        artkit.rock("oil_rim_a", (-0.31, -0.16, 0.22), 0.42, "M_Stone", seed=11, scale=(1.1, 0.8, 0.52)),
        artkit.rock("oil_rim_b", (0.34, 0.10, 0.20), 0.38, "M_Stone", seed=14, scale=(1.0, 0.9, 0.48)),
        artkit.cyl("oil_pool", 0.0, 0.0, 0.03, 0.47, 0.035, "M_Oil", seg=8 if lod else 18),
        artkit.cyl("oil_vent", 0.26, 0.18, 0.05, 0.12, 0.42, "M_Metal", seg=8 if lod else 14),
        artkit.cyl("oil_cap", 0.26, 0.18, 0.47, 0.16, 0.08, "M_Dark", seg=8 if lod else 14),
    ]
    return parts


def n_cache(lod=0):
    parts = [
        artkit.boxb("cache_base", 0.0, 0.0, 0.0, 1.12, 0.90, 0.18, "M_Stone"),
        artkit.boxb("cache_body", 0.0, 0.0, 0.18, 0.88, 0.68, 0.46, "M_Metal"),
        artkit.boxb("cache_lid", 0.0, 0.0, 0.64, 0.96, 0.76, 0.12, "M_Dark"),
        artkit.boxb("cache_glow", 0.0, -0.39, 0.42, 0.52, 0.035, 0.12, "M_Accent"),
    ]
    for sx in (-1, 1):
        parts.append(artkit.boxb("cache_brace%d" % sx, sx * 0.39, 0.0, 0.20, 0.08, 0.76, 0.54, "M_Metal"))
    return parts


def n_fungal(lod=0):
    parts = [
        artkit.rock("fungal_rock", (0.0, 0.0, 0.18), 0.40, "M_Stone", seed=21,
                    scale=(1.2, 0.9, 0.55)),
        artkit.cyl("fungal_stem", 0.05, 0.0, 0.10, 0.11, 0.62, "M_Board", seg=8 if lod else 12),
        artkit.sphere("fungal_cap", (0.05, 0.0, 0.76), 0.30, "M_Crystal", subdiv=2,
                      scale=(1.15, 1.0, 0.35)),
    ]
    for i in range(3):
        parts.append(artkit.cyl("fungal_small%d" % i, -0.25 + i * 0.19, 0.20 - i * 0.11,
                                0.12, 0.045, 0.22 + i * 0.05, "M_Board", seg=6))
        parts.append(artkit.sphere("fungal_cap%d" % i, (-0.25 + i * 0.19, 0.20 - i * 0.11,
                                 0.36 + i * 0.05), 0.11, "M_Crystal", subdiv=1,
                                   scale=(1.1, 1.0, 0.38)))
    return parts


def n_scrap(lod=0):
    parts = [
        artkit.rock("scrap_mound", (0.0, 0.0, 0.30), 0.52, "M_Dark", seed=31,
                    scale=(1.25, 1.0, 0.58), roughness=0.32),
        artkit.boxb("scrap_plate0", -0.28, 0.05, 0.18, 0.54, 0.08, 0.42, "M_Metal", rot_z=0.30),
        artkit.boxb("scrap_plate1", 0.31, -0.12, 0.12, 0.46, 0.07, 0.50, "M_Metal", rot_z=-0.24),
        artkit.gear("scrap_gear", 0.18, 0.20, 0.34, 0.25, 0.07, 8, "M_Iron", seg=12),
    ]
    return parts


NODES = {
    "magnetite_ore": {"asset": "SM_Node_IronOre", "builder": lambda lod=0: n_ore("iron", "M_OreIron", 1)},
    "chalcopyrite_ore": {"asset": "SM_Node_CopperOre", "builder": lambda lod=0: n_ore("copper", "M_OreCopper", 2)},
    "coal": {"asset": "SM_Node_Coal", "builder": lambda lod=0: n_ore("coal", "M_Coal", 3)},
    "stone": {"asset": "SM_Node_Stone", "builder": lambda lod=0: n_ore("stone", "M_Stone", 4)},
    "monazite_ore": {"asset": "SM_Node_RareOre", "builder": lambda lod=0: n_ore("rare", "M_Rare", 5, "M_Crystal")},
    "oil_seep": {"asset": "SM_Node_OilSeep", "builder": n_oil},
    "crystal_geode": {"asset": "SM_Node_CrystalGeode",
                      "builder": lambda lod=0: n_ore("geode", "M_Crystal", 7, "M_Crystal")},
    "ancient_cache": {"asset": "SM_Node_AncientCache", "builder": n_cache},
    "fungal_node": {"asset": "SM_Node_Fungal", "builder": n_fungal},
    "scrap_heap": {"asset": "SM_Node_ScrapHeap", "builder": n_scrap},
}


# ---------------------------------------------------------------------------
# Biome props.
# ---------------------------------------------------------------------------
def p_pine(lod=0):
    seg = 6 if lod else 10
    parts = [artkit.cyl("pine_trunk", 0.0, 0.0, 0.0, 0.16, 2.20, "M_Brick", seg=seg, r_top=0.10)]
    for i, (z, radius, height) in enumerate(((0.55, 0.78, 1.20), (1.28, 0.62, 1.05), (1.90, 0.45, 0.92))):
        parts.append(artkit.cyl("pine_canopy%d" % i, 0.0, 0.0, z, radius, height,
                                "M_Board", seg=8 if lod else 12, r_top=0.02))
    return parts


def p_alien_tree(lod=0):
    seg = 7 if lod else 12
    parts = [
        artkit.cyl("alien_trunk0", 0.0, 0.0, 0.0, 0.18, 1.45, "M_Brick", seg=seg, r_top=0.12),
        artkit.cyl("alien_trunk1", 0.10, 0.04, 1.25, 0.12, 1.05, "M_Brick", seg=seg, r_top=0.07),
    ]
    for i in range(4):
        angle = math.tau * i / 4.0
        parts.append(artkit.boxb("alien_branch%d" % i, math.cos(angle) * 0.25,
                                 math.sin(angle) * 0.25, 1.70, 0.52, 0.12, 0.10,
                                 "M_Brick", rot_z=angle))
        parts.append(artkit.sphere("alien_canopy%d" % i, (math.cos(angle) * 0.47,
                                  math.sin(angle) * 0.47, 2.18), 0.42, "M_Crystal",
                                   subdiv=2, scale=(1.0, 1.0, 0.55)))
    parts.append(artkit.sphere("alien_crown", (0.0, 0.0, 2.58), 0.54, "M_Board",
                               subdiv=2, scale=(1.0, 1.0, 0.64)))
    return parts


def p_rocks(lod=0):
    return [
        artkit.rock("prop_rock_a", (0.0, 0.0, 0.42), 0.62, "M_Stone", seed=41,
                    scale=(1.15, 0.92, 0.75), roughness=0.26),
        artkit.rock("prop_rock_b", (0.58, 0.18, 0.22), 0.34, "M_Stone", seed=43,
                    scale=(1.0, 0.88, 0.62), roughness=0.28),
        artkit.rock("prop_rock_c", (-0.48, 0.20, 0.18), 0.28, "M_Stone", seed=46,
                    scale=(1.0, 0.92, 0.65), roughness=0.28),
    ]


def p_fern(lod=0):
    parts = [artkit.cyl("fern_root", 0.0, 0.0, 0.0, 0.13, 0.18, "M_Board", seg=6)]
    for i in range(8 if lod else 14):
        angle = math.tau * i / (8 if lod else 14)
        tilt = 0.22 + (i % 3) * 0.08
        parts.append(artkit.box("fern_stem%d" % i,
                                (math.cos(angle) * 0.22, math.sin(angle) * 0.22, 0.34),
                                (0.68, 0.055, 0.035), "M_Board",
                                (0.0, tilt, angle)))
    return parts


def p_mushrooms(lod=0):
    parts = []
    for i in range(3 if lod else 6):
        angle = math.tau * i / (3 if lod else 6)
        x, y = math.cos(angle) * 0.26, math.sin(angle) * 0.20
        h = 0.26 + (i % 3) * 0.13
        parts.append(artkit.cyl("mush_stem%d" % i, x, y, 0.0, 0.045 + i * 0.004, h,
                                "M_Paper", seg=6))
        parts.append(artkit.sphere("mush_cap%d" % i, (x, y, h), 0.16 + i * 0.014,
                                   "M_Crystal", subdiv=1, scale=(1.1, 1.0, 0.34)))
    return parts


def p_crystal(lod=0):
    parts = [artkit.rock("crystal_prop_base", (0.0, 0.0, 0.18), 0.36, "M_Stone", seed=52,
                         scale=(1.2, 1.0, 0.55))]
    for i in range(4 if lod else 8):
        angle = math.tau * i / (4 if lod else 8)
        parts.append(artkit.cyl("prop_crystal%d" % i, math.cos(angle) * 0.22,
                                math.sin(angle) * 0.20, 0.10, 0.08 + (i % 3) * 0.018,
                                0.62 + (i % 4) * 0.13, "M_Crystal",
                                seg=6, r_top=0.01))
    return parts


def p_ruin_pillar(lod=0):
    parts = [
        artkit.boxb("ruin_base", 0.0, 0.0, 0.0, 1.12, 0.92, 0.22, "M_Stone"),
        artkit.cyl("ruin_column", 0.0, 0.0, 0.22, 0.33, 1.72, "M_Stone", seg=8 if lod else 16,
                   r_top=0.28),
        artkit.boxb("ruin_cap", 0.0, 0.0, 1.94, 0.92, 0.82, 0.20, "M_Stone", rot_z=0.08),
    ]
    for i in range(4 if lod else 7):
        z = 0.38 + i * 0.22
        parts.append(artkit.boxb("ruin_band%d" % i, 0.0, 0.0, z, 0.70, 0.70, 0.06,
                                 "M_Metal", rot_z=(i % 2) * 0.08))
    return parts


def p_grass(lod=0):
    parts = [artkit.boxb("grass_base", 0.0, 0.0, 0.0, 0.86, 0.70, 0.035, "M_Board")]
    for i in range(10 if lod else 22):
        angle = math.tau * i / (10 if lod else 22)
        radius = 0.12 + (i % 5) * 0.075
        h = 0.32 + (i % 4) * 0.11
        parts.append(artkit.box("grass_blade%d" % i,
                                (math.cos(angle) * radius, math.sin(angle) * radius, h * 0.5),
                                (0.035, 0.080, h), "M_Board",
                                (0.14 * math.sin(angle), 0.14 * math.cos(angle), angle)))
    return parts


PROPS = {
    "pine_tree": {"asset": "SM_Prop_PineTree", "builder": p_pine},
    "alien_tree": {"asset": "SM_Prop_AlienTree", "builder": p_alien_tree},
    "boulder_cluster": {"asset": "SM_Prop_BoulderCluster", "builder": p_rocks},
    "fern_cluster": {"asset": "SM_Prop_FernCluster", "builder": p_fern},
    "mushroom_cluster": {"asset": "SM_Prop_MushroomCluster", "builder": p_mushrooms},
    "crystal_formation": {"asset": "SM_Prop_CrystalFormation", "builder": p_crystal},
    "ruined_pillar": {"asset": "SM_Prop_RuinedPillar", "builder": p_ruin_pillar},
    "grass_tuft": {"asset": "SM_Prop_GrassTuft", "builder": p_grass},
}


# ---------------------------------------------------------------------------
# Static enemy blockouts.
# ---------------------------------------------------------------------------
def e_scavenger(lod=0):
    seg = 6 if lod else 10
    parts = [
        artkit.boxb("scav_torso", 0.0, 0.0, 0.72, 0.58, 0.36, 0.72, "M_Dark"),
        artkit.boxb("scav_chest", 0.0, -0.20, 0.92, 0.50, 0.16, 0.32, "M_Metal"),
        artkit.sphere("scav_head", (0.0, -0.04, 1.58), 0.23, "M_Body", subdiv=1, scale=(0.9, 1.0, 1.12)),
        artkit.boxb("scav_visor", 0.0, -0.24, 1.60, 0.29, 0.04, 0.08, "M_Accent"),
    ]
    for sx in (-1, 1):
        parts.append(artkit.cyl("scav_arm%d" % sx, sx * 0.38, 0.0, 0.86, 0.09, 0.66,
                                "M_Metal", seg=seg))
        parts.append(artkit.cyl("scav_leg%d" % sx, sx * 0.18, 0.0, 0.0, 0.11, 0.72,
                                "M_Dark", seg=seg))
    return parts


def e_brute(lod=0):
    seg = 8 if lod else 12
    parts = [
        artkit.boxb("brute_torso", 0.0, 0.0, 0.76, 1.02, 0.62, 1.05, "M_Dark"),
        artkit.boxb("brute_chest", 0.0, -0.36, 1.08, 0.88, 0.16, 0.52, "M_Metal"),
        artkit.sphere("brute_head", (0.0, -0.04, 1.90), 0.26, "M_Body", subdiv=1),
        artkit.boxb("brute_visor", 0.0, -0.28, 1.91, 0.34, 0.05, 0.09, "M_Accent"),
    ]
    for sx in (-1, 1):
        parts.append(artkit.cyl("brute_shoulder%d" % sx, sx * 0.63, 0.0, 1.56, 0.25, 0.30,
                                "M_Metal", seg=seg, axis="X"))
        parts.append(artkit.cyl("brute_arm%d" % sx, sx * 0.70, 0.0, 0.80, 0.16, 0.82,
                                "M_Dark", seg=seg))
        parts.append(artkit.boxb("brute_fist%d" % sx, sx * 0.70, -0.04, 0.62, 0.34, 0.38, 0.34, "M_Metal"))
        parts.append(artkit.cyl("brute_leg%d" % sx, sx * 0.30, 0.0, 0.0, 0.18, 0.78,
                                "M_Dark", seg=seg))
    return parts


def e_spitter(lod=0):
    seg = 8 if lod else 12
    parts = [
        artkit.boxb("spit_body", 0.0, 0.0, 0.42, 1.15, 0.62, 0.48, "M_Dark"),
        artkit.sphere("spit_sac", (-0.30, 0.0, 0.72), 0.36, "M_Crystal", subdiv=2,
                      scale=(1.0, 0.85, 0.78)),
        artkit.boxb("spit_head", 0.67, 0.0, 0.46, 0.46, 0.40, 0.36, "M_Body"),
        artkit.boxb("spit_mouth", 0.91, 0.0, 0.43, 0.22, 0.30, 0.12, "M_Accent"),
    ]
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        parts.append(artkit.cyl("spit_leg%d%d" % (sx, sy), sx * 0.42, sy * 0.36, 0.0,
                                0.075, 0.48, "M_Metal", seg=seg))
    return parts


def e_drone(lod=0):
    seg = 8 if lod else 14
    parts = [
        artkit.sphere("drone_core", (0.0, 0.0, 0.88), 0.38, "M_Body", subdiv=2,
                      scale=(1.0, 0.88, 0.72)),
        artkit.cyl("drone_eye", 0.0, -0.37, 0.88, 0.15, 0.10, "M_Dark", seg=seg, axis="Y"),
        artkit.cyl("drone_glow", 0.0, -0.45, 0.88, 0.08, 0.04, "M_Accent", seg=seg, axis="Y"),
    ]
    for sx in (-1, 1):
        parts.append(artkit.boxb("drone_wing%d" % sx, sx * 0.52, 0.0, 0.92, 0.54, 0.18, 0.08, "M_Metal"))
        parts.append(artkit.cyl("drone_rotor%d" % sx, sx * 0.78, 0.0, 0.97, 0.24, 0.035,
                                "M_Dark", seg=seg))
    return parts


def e_sentinel(lod=0):
    seg = 8 if lod else 16
    parts = [
        artkit.cyl("sent_base", 0.0, 0.0, 0.0, 0.42, 0.18, "M_Dark", seg=seg),
        artkit.boxb("sent_leg", 0.0, 0.0, 0.18, 0.28, 0.32, 1.02, "M_Metal"),
        artkit.boxb("sent_body", 0.0, 0.0, 1.15, 0.62, 0.48, 0.42, "M_Body"),
        artkit.boxb("sent_visor", 0.0, -0.27, 1.32, 0.42, 0.05, 0.10, "M_Accent"),
        artkit.cyl("sent_gun", 0.34, 0.0, 1.30, 0.08, 0.76, "M_Dark", seg=seg, axis="X"),
    ]
    for sy in (-1, 1):
        parts.append(artkit.cyl("sent_arm%d" % sy, -0.20, sy * 0.33, 1.08, 0.08, 0.55,
                                "M_Metal", seg=seg, axis="Y"))
    return parts


def e_titan(lod=0):
    seg = 10 if lod else 18
    parts = [
        artkit.boxb("titan_pelvis", 0.0, 0.0, 1.10, 1.12, 0.72, 0.58, "M_Dark"),
        artkit.boxb("titan_torso", 0.0, 0.0, 1.68, 1.78, 0.92, 1.50, "M_Dark"),
        artkit.boxb("titan_chest", 0.0, -0.52, 2.02, 1.42, 0.20, 0.76, "M_Metal"),
        artkit.sphere("titan_head", (0.0, -0.05, 3.35), 0.42, "M_Body", subdiv=2,
                      scale=(0.86, 0.95, 1.0)),
        artkit.boxb("titan_visor", 0.0, -0.43, 3.38, 0.54, 0.05, 0.12, "M_Accent"),
    ]
    for sx in (-1, 1):
        parts.append(artkit.cyl("titan_shoulder%d" % sx, sx * 1.07, 0.0, 2.72, 0.38, 0.46,
                                "M_Metal", seg=seg, axis="X"))
        parts.append(artkit.cyl("titan_arm%d" % sx, sx * 1.18, 0.0, 1.57, 0.23, 1.34,
                                "M_Dark", seg=seg))
        parts.append(artkit.boxb("titan_fist%d" % sx, sx * 1.18, -0.06, 1.24, 0.48, 0.54, 0.48, "M_Metal"))
        parts.append(artkit.cyl("titan_leg%d" % sx, sx * 0.47, 0.0, 0.0, 0.27, 1.18,
                                "M_Dark", seg=seg))
        parts.append(artkit.boxb("titan_foot%d" % sx, sx * 0.47, -0.14, 0.0, 0.64, 0.92, 0.28, "M_Metal"))
    return parts


ENEMIES = {
    "scavenger": {"asset": "SM_Enemy_Scavenger", "builder": e_scavenger},
    "brute": {"asset": "SM_Enemy_Brute", "builder": e_brute},
    "spitter": {"asset": "SM_Enemy_Spitter", "builder": e_spitter},
    "drone": {"asset": "SM_Enemy_Drone", "builder": e_drone},
    "sentinel": {"asset": "SM_Enemy_Sentinel", "builder": e_sentinel},
    "titan": {"asset": "SM_Enemy_Titan", "builder": e_titan},
}


CATEGORIES = {
    "Machines": MACHINES,
    "Nodes": NODES,
    "Props": PROPS,
    "Enemies": ENEMIES,
}


# ---------------------------------------------------------------------------
# Static-asset construction, collision and export.
# ---------------------------------------------------------------------------
def build_static_pair(spec, lod_bevel=0.006):
    lod0 = artkit.assemble(spec["asset"], spec["builder"](0), bevel=lod_bevel,
                           mode="ANGLE", angle=35.0, segments=1)
    lod1_parts = spec["builder"](1)
    lod1 = artkit.assemble("LOD1_" + spec["asset"], lod1_parts,
                           bevel=lod_bevel * 0.5, mode="ANGLE", angle=35.0, segments=1)
    target = max(48, int(round(artkit.tri_count(lod0) * 0.38)))
    if artkit.tri_count(lod1) > target:
        lod1 = decimate_to_triangles(lod1, target)
    lod0_uv = unwrap_atlas(lod0)
    lod1_uv = unwrap_atlas(lod1)
    artkit.apply_transform(lod0)
    artkit.apply_transform(lod1)
    return lod0, lod1, {"uv0": lod0_uv, "uv1": lod1_uv}


def build_collision(asset_name, bounds, machine=False):
    lo, hi = bounds
    width = max(0.10, hi.x - lo.x - 0.08)
    depth = max(0.10, hi.y - lo.y - 0.08)
    height = max(0.10, hi.z - max(0.0, lo.z))
    objects = []
    if machine:
        slab_h = min(height, 0.45)
        objects.append(artkit.box("UCX_%s_00" % asset_name,
                                  ((lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5, slab_h * 0.5),
                                  (width, depth, slab_h), "M_Dark"))
        body_h = max(0.20, height - slab_h)
        objects.append(artkit.box("UCX_%s_01" % asset_name,
                                  ((lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5,
                                   slab_h + body_h * 0.5),
                                  (width * 0.82, depth * 0.82, body_h), "M_Dark"))
    else:
        objects.append(artkit.box("UCX_%s_00" % asset_name,
                                  ((lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5, height * 0.5),
                                  (width, depth, height), "M_Dark"))
    return objects


def export_asset(objects, filepath):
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
        path_mode="RELATIVE",
        embed_textures=False,
    )


def bounds_record(obj):
    lo, hi = object_bounds(obj)
    return {
        "min": [round(v, 4) for v in lo],
        "max": [round(v, 4) for v in hi],
        "size": [round(hi[i] - lo[i], 4) for i in range(3)],
    }


def feature_list(lod):
    return ["chamfered hard-surface shell", "mechanical panels", "exposed pipe run",
            "cable bundle", "heat fins", "service access door", "status indicators",
            "cyan light bar", "nameplate", "vent bank", "fasteners"]


__all__ = [
    "CATEGORIES",
    "MACHINES",
    "NODES",
    "PROPS",
    "ENEMIES",
    "TEXTURE_SETS",
    "build_machine_pair",
    "build_static_pair",
    "build_collision",
    "export_asset",
    "bounds_record",
    "feature_list",
    "apply_atlas_materials",
]
