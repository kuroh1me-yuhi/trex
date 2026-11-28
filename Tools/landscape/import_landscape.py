# -*- coding: utf-8 -*-
"""
Import the baked procedural heightmap as a real ULandscape (8 km x 8 km, 4 m spacing).

Pipeline
    1. in game / PIE:   world.terrain.exportheightmap E:/gameset/Saved/Landscape/Heightmap.png
    2. here (editor):   py E:/gameset/Tools/landscape/import_landscape.py
    3. in the landscape editor mode: New Landscape -> Import from File (numbers below)

WHAT IS **VERIFIED** IN UE 5.8 SOURCES (D:/ue/UE_5.8/Engine) - and what is therefore scriptable
-------------------------------------------------------------------------------------------------
* ALandscape / ALandscapeProxy  (Runtime/Landscape)
    - BlueprintCallable: EditorSetLandscapeMaterial, EditorApplySpline,
      SetLandscapeMaterial{Texture,Vector,Scalar}ParameterValue, ChangeLODDistanceFactor,
      RenderHeightmap/RenderWeightmap(s), GetTargetLayerNames, GetEditLayersBP,
      GetEditLayerByNameBP, ForceLayersFullUpdate, GetGrassEnabled/SetGrassEnabled ...
      => python CAN assign the landscape material and read/write actor transforms.
    - NOT BlueprintCallable (C++ only, so NOT reachable from python):
      GetHeightAtLocation, GetHeightValues, CreateLandscapeInfo, Import/Create landscape.
    - There is no ALandscape::Import(...) any more in 5.8 (removed with the edit-layer rework).
* ULandscapeSubsystem (Runtime/Landscape/Public/LandscapeSubsystem.h): zero UFUNCTIONs.
* ULandscapeEditorObject (Editor/LandscapeEditor/Public/LandscapeEditorObject.h): a UCLASS full of
  EditAnywhere properties (NewLandscape_ComponentCount / _QuadsPerSection / _SectionsPerComponent /
  _Scale / _Location / _Material, ImportLandscape_HeightmapFilename, bFlipYAxis,
  ImportLandscape_Layers, ...) but **zero UFUNCTIONs** - python can set properties on it and still
  cannot press "Create".
* The code that actually creates / imports a landscape is the editor-mode widget C++:
    FLandscapeEditorDetailCustomization_NewLandscape::OnCreateButtonClicked()   (LandscapeEditor/Private)
    FLandscapeEditorDetailCustomization_ImportExport::OnImportExportButtonClicked()
  Both live in the LandscapeEditor module's **Private** folder, are not UE_API-exported, and the
  engine's own tests reach them only because they are compiled inside that module
  (LandscapeEditor/Private/Tests/LandscapeCoreWorkflowTests.cpp:338 CreateLandscape()).
  => Neither python (no reflection) nor our game module (private header) can call them.
* No console command exists for landscape creation or heightmap import
  (grep FAutoConsoleCommand in Source/Runtime/Landscape and Source/Editor/LandscapeEditor: only
  debug/grass commands).

CONCLUSION (verified, not assumed): UE 5.8 exposes **no Python API** to create a landscape or to
import a heightmap into one. The 3 clicks in step 3 cannot be automated from python today. This
script therefore
    (a) verifies the baked files (PNG header, json sidecar) before you start,
    (b) prints the exact import numbers, ready to type,
    (c) with LMAP_MODE=apply: finds the landscape you created and applies location / scale /
        material / tiling from the json (things that ARE scriptable), then reports the bounds so the
        alignment with the procedural ground can be checked,
    (d) with LMAP_MODE=spawn: spawns an empty ALandscape actor at the right transform (no
        components - a placeholder only; UE will not generate geometry from python).

Run (headless, from the project root):
    "D:/ue/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe" "E:/gameset/World.uproject" ^
        -ExecCmds="py E:/gameset/Tools/landscape/import_landscape.py; quit" -unattended -nosplash

Environment variables (all optional):
    LMAP_BASE      base path of the export, without extension
                   (default E:/gameset/Saved/Landscape/Heightmap)
    LMAP_MATERIAL  material to assign (default /Game/Art/Materials/M_Landscape_Ground)
    LMAP_MODE      steps | apply | spawn   (default steps)
"""
import json
import os
import struct
import sys

import unreal

DEFAULT_BASE = "E:/gameset/Saved/Landscape/Heightmap"
DEFAULT_MATERIAL = "/Game/Art/Materials/M_Landscape_Ground"

LOG_PREFIX = "[LMAP]"


# ------------------------------------------------------------------------------------------------
# small helpers
# ------------------------------------------------------------------------------------------------
def log(message):
    unreal.log("%s %s" % (LOG_PREFIX, message))


def warn(message):
    unreal.log_warning("%s %s" % (LOG_PREFIX, message))


def env(name, default):
    value = os.environ.get(name)
    if value is None or value == "":
        return default
    return value


def cli_override(name, default):
    """Last resort: `py script.py key=value` (UE's py command does not forward argv, so this is
    only used when the script is executed by another python host)."""
    for arg in sys.argv[1:]:
        if arg.startswith(name + "="):
            return arg.split("=", 1)[1]
    return default


# ------------------------------------------------------------------------------------------------
# file verification (no PIL / no unreal asset needed)
# ------------------------------------------------------------------------------------------------
def read_png_header(path):
    """Return (width, height, bit_depth, colour_type) from a PNG's IHDR, or None."""
    try:
        with open(path, "rb") as handle:
            head = handle.read(33)
    except IOError:
        return None
    if len(head) < 33 or head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
        return None
    width, height = struct.unpack(">II", head[16:24])
    bit_depth = head[24]
    colour_type = head[25]
    return (width, height, bit_depth, colour_type)


def load_sidecar(base_path):
    json_path = base_path + ".json"
    if not os.path.isfile(json_path):
        warn("sidecar missing: %s (run world.terrain.exportheightmap first)" % json_path)
        return None
    with open(json_path, "r") as handle:
        info = json.load(handle)
    log("sidecar: %s" % json_path)
    return info


def describe(info):
    landscape = info.get("landscape", {})
    verts = info.get("verticesX", 0)
    spacing_cm = info.get("spacingCm", 0.0)
    span_m = (verts - 1) * spacing_cm * 0.01
    log("heightmap  %d x %d vertices, %.1f cm spacing -> %.1f m x %.1f m"
        % (verts, info.get("verticesY", 0), spacing_cm, span_m, span_m))
    log("origin     (%.1f, %.1f) m  (centred on the world origin)"
        % (info.get("originXMeters", 0.0), info.get("originYMeters", 0.0)))
    log("heights    minCm=%.1f maxCm=%.1f seaLevelCm=%.1f"
        % (info.get("minCm", 0.0), info.get("maxCm", 0.0), info.get("seaLevelCm", 0.0)))
    log("landscape  location=(%.1f, %.1f, %.1f)  scale=(%.1f, %.1f, %.6f)"
        % (landscape.get("locationXCm", 0.0), landscape.get("locationYCm", 0.0),
           landscape.get("locationZCm", 0.0), landscape.get("scaleX", 100.0),
           landscape.get("scaleY", 100.0), landscape.get("scaleZ", 1.0)))
    log("tiling     components=%d x %d, section size=%d, sections/component=%d, quads/side=%d"
        % (landscape.get("componentCountX", 32), landscape.get("componentCountY", 32),
           landscape.get("quadsPerSection", 63), landscape.get("sectionsPerComponent", 1),
           landscape.get("totalQuadsPerSide", 2016)))
    return landscape


def print_manual_steps(info, base_path, material_path):
    landscape = info.get("landscape", {})
    verts = info.get("verticesX", 0)
    location = landscape.get("locationXCm", 0.0), landscape.get("locationYCm", 0.0), landscape.get(
        "locationZCm", 0.0)
    scale = landscape.get("scaleX", 100.0), landscape.get("scaleY", 100.0), landscape.get(
        "scaleZ", 1.0)
    log("manual import (UE 5.8 Landscape mode, these are the only steps that are not scriptable):")
    log("  1. Place Actors / Landscape mode -> New Landscape")
    log("  2. Location X=%.1f Y=%.1f Z=%.1f" % location)
    log("  3. Scale   X=%.1f Y=%.1f Z=%.6f" % scale)
    log("  4. Section Size = %d, Sections Per Component = %d, Number of Components = %dx%d"
        % (landscape.get("quadsPerSection", 63), landscape.get("sectionsPerComponent", 1),
           landscape.get("componentCountX", 32), landscape.get("componentCountY", 32)))
    log("  5. Material = %s" % material_path)
    log("  6. Import from File -> %s.png  (Flip Y Axis UNCHECKED, resolution %d x %d)"
        % (base_path, verts, verts))
    log("  7. `world.terrain.landscape 1` is already the default; near chunks stay off")


# ------------------------------------------------------------------------------------------------
# editor side
# ------------------------------------------------------------------------------------------------
def all_level_actors():
    subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    if subsystem is None:
        return []
    return subsystem.get_all_level_actors()


def is_landscape(actor):
    """unreal.Landscape is a reflected UClass; fall back to the class name if this build hides
    it from python for some reason."""
    try:
        return isinstance(actor, unreal.Landscape)
    except AttributeError:
        return actor.get_class().get_name() in ("Landscape", "LandscapeStreamingProxy")


def find_landscape():
    found = []
    for actor in all_level_actors():
        if is_landscape(actor):
            found.append(actor)
    return found


def load_material(material_path):
    if not unreal.EditorAssetLibrary.does_asset_exist(material_path):
        warn("material not found: %s (run Tools/landscape/make_landscape_material.py first)"
             % material_path)
        return None
    material = unreal.EditorAssetLibrary.load_asset(material_path)
    log("material loaded: %s" % material.get_path_name())
    return material


def apply_to_landscape(landscape, info, material):
    """Everything that IS scriptable on an existing landscape: transform + material."""
    values = info.get("landscape", {})
    location = unreal.Vector(values.get("locationXCm", 0.0), values.get("locationYCm", 0.0),
                             values.get("locationZCm", 0.0))
    scale = unreal.Vector(values.get("scaleX", 100.0), values.get("scaleY", 100.0),
                          values.get("scaleZ", 1.0))
    landscape.set_actor_location(location, False, False)
    landscape.set_actor_scale3d(scale)
    log("applied transform to %s: location=%s scale=%s"
        % (landscape.get_actor_name(), location, scale))
    if material is not None:
        try:
            # Verified: `EditorSetLandscapeMaterial` is a BlueprintSetter UFUNCTION on
            # ALandscapeProxy (LandscapeProxy.h:1021), so it is callable from python.
            landscape.editor_set_landscape_material(material)
            log("assigned landscape material: %s" % material.get_path_name())
        except Exception as error:  # noqa: BLE001 - report, never abort the run
            warn("editor_set_landscape_material failed (%s); trying the property" % error)
            landscape.set_editor_property("landscape_material", material)
    try:
        origin, extent = landscape.get_actor_bounds(False)
        log("bounds origin=%s extent=%s (expected %.1f m across, so extent ~%.1f)"
            % (origin, extent, (info.get("verticesX", 0) - 1) * info.get("spacingCm", 0.0) * 0.01,
               (info.get("verticesX", 0) - 1) * info.get("spacingCm", 0.0) * 0.01 * 0.5))
    except Exception as error:  # noqa: BLE001
        warn("get_actor_bounds failed: %s" % error)


def spawn_placeholder(info):
    """Creates an ALandscape actor at the right transform. It has NO components: UE 5.8 cannot
    generate landscape geometry from python, so this is only a marker for the manual import."""
    values = info.get("landscape", {})
    location = unreal.Vector(values.get("locationXCm", 0.0), values.get("locationYCm", 0.0),
                             values.get("locationZCm", 0.0))
    if not hasattr(unreal, "Landscape"):
        warn("unreal.Landscape is not exposed in this build - spawn skipped")
        return None
    subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actor = subsystem.spawn_actor_from_class(unreal.Landscape, location, unreal.Rotator(0.0, 0.0, 0.0))
    if actor is None:
        warn("spawn_actor_from_class(unreal.Landscape) returned None")
        return None
    actor.set_actor_scale3d(unreal.Vector(values.get("scaleX", 100.0), values.get("scaleY", 100.0),
                                         values.get("scaleZ", 1.0)))
    warn("placeholder ALandscape created WITHOUT components - it draws nothing. Use the manual "
         "Import from File steps to get real geometry.")
    return actor


# ------------------------------------------------------------------------------------------------
# main
# ------------------------------------------------------------------------------------------------
def main():
    base_path = cli_override("base", env("LMAP_BASE", DEFAULT_BASE))
    base_path = base_path[:-4] if base_path.lower().endswith((".png", ".raw")) else base_path
    material_path = env("LMAP_MATERIAL", DEFAULT_MATERIAL)
    mode = env("LMAP_MODE", "steps").lower()

    log("base=%s mode=%s material=%s" % (base_path, mode, material_path))

    info = load_sidecar(base_path)
    if info is None:
        return

    png_path = base_path + ".png"
    header = read_png_header(png_path)
    if header is None:
        warn("PNG missing or not a PNG: %s" % png_path)
    else:
        width, height, bit_depth, colour_type = header
        log("png header: %dx%d bitDepth=%d colourType=%d (want %dx%d, 16, 0=grayscale)"
            % (width, height, bit_depth, colour_type, info.get("verticesX", 0),
               info.get("verticesY", 0)))
        if (width, height) != (info.get("verticesX"), info.get("verticesY")):
            warn("PNG size does not match the sidecar - re-export")
        if bit_depth != 16 or colour_type != 0:
            warn("PNG is not 16-bit grayscale - the landscape will be low quality")

    landscape_info = describe(info)

    landscapes = find_landscape()
    log("landscapes in the current level: %d %s"
        % (len(landscapes), [actor.get_actor_name() for actor in landscapes]))

    material = load_material(material_path)

    if mode == "apply":
        if not landscapes:
            warn("no ALandscape found: do the manual import first, then re-run with LMAP_MODE=apply")
            print_manual_steps(info, base_path, material_path)
            return
        for landscape in landscapes:
            apply_to_landscape(landscape, info, material)
        return

    if mode == "spawn":
        actor = spawn_placeholder(info)
        if actor is not None:
            apply_to_landscape(actor, info, material)
        print_manual_steps(info, base_path, material_path)
        return

    # default: print the exact numbers (the only step that is not automatable in 5.8)
    log("expected landscape: %s" % landscape_info)
    print_manual_steps(info, base_path, material_path)
    log("done - for an existing landscape run with LMAP_MODE=apply to set transform + material")


main()
