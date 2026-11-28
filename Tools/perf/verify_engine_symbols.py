#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""turn 52: verify every engine symbol / cvar used by the [PERF] telemetry and by
world.perf.preset actually exists in the installed UE source + this project's source.

No compiler needed. Read-only: it only greps files.

    python Tools/perf/verify_engine_symbols.py
    python Tools/perf/verify_engine_symbols.py --engine-root D:/ue/UE_5.8
    python Tools/perf/verify_engine_symbols.py --engine-root ... --project-root E:/gameset

Exit code 0 = every check passed, 1 = at least one symbol/cvar is missing.
"""

import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_PROJECT = os.path.dirname(os.path.dirname(HERE))  # Tools/perf -> project root

# (label, path relative to engine root, needle)
ENGINE_CHECKS = [
    ("GAverageFPS        (frame_ms source)",
     "Engine/Source/Runtime/Engine/Private/UnrealEngine.cpp", "ENGINE_API float GAverageFPS"),
    ("GAverageMS         (frame_ms source)",
     "Engine/Source/Runtime/Engine/Private/UnrealEngine.cpp", "ENGINE_API float GAverageMS"),
    ("GGameThreadTime    (game_ms source)",
     "Engine/Source/Runtime/RenderCore/Public/RenderTimer.h", "RENDERCORE_API uint32 GGameThreadTime"),
    ("GRenderThreadTime  (render_ms source)",
     "Engine/Source/Runtime/RenderCore/Public/RenderTimer.h", "RENDERCORE_API uint32 GRenderThreadTime"),
    ("GNumDrawCallsRHI   (drawcalls source)",
     "Engine/Source/Runtime/RHI/Public/RHIStats.h", "RHI_API int32 GNumDrawCallsRHI"),
    ("GNumPrimitivesDrawnRHI (prims source)",
     "Engine/Source/Runtime/RHI/Public/RHIStats.h", "RHI_API int32 GNumPrimitivesDrawnRHI"),
    ("RHIGetGPUUsage     (vram source)",
     "Engine/Source/Runtime/RHI/Public/DynamicRHI.h", "RHIGetGPUUsageType RHIGetGPUUsage"),
    ("FRHIGPUUsageFractions::CurrentProcessMemoryUsage",
     "Engine/Source/Runtime/RHI/Public/DynamicRHI.h", "CurrentProcessMemoryUsage"),
    ("GRHISupportsGPUUsage",
     "Engine/Source/Runtime/RHI/Public/RHIGlobals.h", "SupportsGPUUsage"),
    ("FTSTicker::AddTicker",
     "Engine/Source/Runtime/Core/Public/Containers/Ticker.h", "FDelegateHandle AddTicker"),
    ("FConsoleVariableDelegate (cvar changed callback)",
     "Engine/Source/Runtime/Core/Public/HAL/IConsoleManager.h", "FConsoleVariableDelegate, IConsoleVariable*"),
    ("TAutoConsoleVariable + OnChanged callback ctor",
     "Engine/Source/Runtime/Core/Public/HAL/IConsoleManager.h", "const FConsoleVariableDelegate& Callback"),
    ("FApp::GetDeltaTime",
     "Engine/Source/Runtime/Core/Public/Misc/App.h", "static double GetDeltaTime()"),
    ("FPlatformTime::ToMilliseconds(uint32)",
     "Engine/Source/Runtime/Core/Public/GenericPlatform/GenericPlatformTime.h", "ToMilliseconds( const uint32 Cycles"),
    ("ECVF_SetByCode",
     "Engine/Source/Runtime/Core/Public/HAL/IConsoleManager.h", "ECVF_SetByCode ="),
    ("cvar priority rule (NewPri >= OldPri)",
     "Engine/Source/Runtime/Core/Private/HAL/ConsoleManager.cpp", "bool bRet = NewPri >= OldPri"),
    ("MAX_NUM_GPUS (index [0] is legal)",
     "Engine/Source/Runtime/RHI/Public/MultiGPU.h", "define MAX_NUM_GPUS"),
]

# (cvar, path relative to engine root)
ENGINE_CVARS = [
    ("r.DynamicGlobalIlluminationMethod", "Engine/Source/Runtime/Renderer/Private/IndirectLightRendering.cpp"),
    ("r.ReflectionMethod", "Engine/Source/Runtime/Renderer/Private/IndirectLightRendering.cpp"),
    ("r.Lumen.Reflections.Allow", "Engine/Source/Runtime/Renderer/Private/Lumen/LumenReflections.cpp"),
    ("r.Shadow.Virtual.Enable", "Engine/Source/Runtime/Renderer/Private/VirtualShadowMaps/VirtualShadowMapArray.cpp"),
    ("r.Shadow.CSM.MaxCascades", "Engine/Source/Runtime/Renderer/Private/SceneRendering.cpp"),
    ("r.Shadow.MaxCSMResolution", "Engine/Source/Runtime/Core/Private/HAL/ConsoleManager.cpp"),
    ("r.Shadow.Virtual.ResolutionLodBiasDirectional",
     "Engine/Source/Runtime/Renderer/Private/VirtualShadowMaps/VirtualShadowMapCacheManager.cpp"),
    ("r.VolumetricCloud", "Engine/Source/Runtime/Renderer/Private/VolumetricCloudRendering.cpp"),
    ("r.VolumetricCloud.ViewRaySampleMaxCount",
     "Engine/Source/Runtime/Renderer/Private/VolumetricCloudRendering.cpp"),
    ("r.VolumetricCloud.SampleMinCount",
     "Engine/Source/Runtime/Renderer/Private/VolumetricCloudRendering.cpp"),
    ("r.VolumetricCloud.ReflectionRaySampleMaxCount",
     "Engine/Source/Runtime/Renderer/Private/VolumetricCloudRendering.cpp"),
    ("r.AmbientOcclusion.Method",
     "Engine/Source/Runtime/Renderer/Private/CompositionLighting/PostProcessAmbientOcclusion.cpp"),
    ("r.AmbientOcclusionLevels",
     "Engine/Source/Runtime/Renderer/Private/CompositionLighting/PostProcessAmbientOcclusion.cpp"),
    ("r.MaxAnisotropy", "Engine/Source/Runtime/Engine/Private/UnrealEngine.cpp"),
    ("r.Streaming.PoolSize", "Engine/Source/Runtime/Engine/Private/Streaming/TextureStreamingHelpers.cpp"),
    ("r.ScreenPercentage", "Engine/Source/Runtime/Engine/Private/LegacyScreenPercentageDriver.cpp"),
    ("r.TSR.Resurrection", "Engine/Source/Runtime/Renderer/Private/PostProcess/TemporalSuperResolution.cpp"),
    ("r.TSR.ReprojectionField", "Engine/Source/Runtime/Renderer/Private/PostProcess/TemporalSuperResolution.cpp"),
    ("r.TSR.History.ScreenPercentage",
     "Engine/Source/Runtime/Renderer/Private/PostProcess/TemporalSuperResolution.cpp"),
]

# (cvar, path relative to project root)
PROJECT_CHECKS = [
    ("world.perf.preset", "Source/FactoryGame/Private/FactorySettings.cpp"),
    ("world.perf.clouds", "Source/FactoryGame/Private/FactorySettings.cpp"),
    ("world.perf.log", "Source/FactoryGame/Private/FactorySettings.cpp"),
    ("world.perf.interval", "Source/FactoryGame/Private/FactorySettings.cpp"),
    ("world.w1.vegbudget", "Source/FactoryGame/Private/FactoryVegetationScatter.cpp"),
    ("world.w1.vegchunks", "Source/FactoryGame/Private/FactoryVegetationScatter.cpp"),
    ("world.w1.vegslice", "Source/FactoryGame/Private/FactoryVegetationScatter.cpp"),
    ("world.w1.grassshadow", "Source/FactoryGame/Private/FactoryVegetationScatter.cpp"),
    ("world.w1.grassdensity", "Source/FactoryGame/Private/FactoryVegetationScatter.cpp"),
    ("world.w1.flowerdensity", "Source/FactoryGame/Private/FactoryVegetationScatter.cpp"),
    ("world.veg.scatter", "Source/FactoryGame/Private/FactoryVegetationScatter.cpp"),
    ("world.terrain.nearsync", "Source/FactoryGame/Private/FactoryTerrainMesh.cpp"),
    ("world.terrain.lod.rebase", "Source/FactoryGame/Private/FactoryTerrainMesh.cpp"),
    ("world.terrain.lod", "Source/FactoryGame/Private/FactoryTerrainMesh.cpp"),
    ("world.terrain.lod.farstep", "Source/FactoryGame/Private/FactoryTerrainMesh.cpp"),
    ("world.terrain.window", "Source/FactoryGame/Private/FactoryTerrainMesh.cpp"),
    ("world.terrain.nearcollision", "Source/FactoryGame/Private/FactoryTerrainMesh.cpp"),
    ("world.terrain.perf", "Source/FactoryGame/Private/FactoryTerrainMesh.cpp"),
    ("world.atmos", "Source/FactoryGame/Private/FactorySceneLighting.cpp"),
    ("world.look.sky.keepclouds", "Source/FactoryGame/Private/FactorySceneLighting.cpp"),
    ("world.look.sky.mode", "Source/FactoryGame/Private/FactorySceneLighting.cpp"),
]


def candidates_for_engine(project_root):
    found = []
    env = os.environ.get("UE_ENGINE_ROOT")
    if env:
        found.append(env)
    # Tools/make-package.ps1 pins the default engine root; honour it.
    ps = os.path.join(project_root, "Tools", "make-package.ps1")
    if os.path.isfile(ps):
        try:
            text = open(ps, "r", encoding="utf-8", errors="ignore").read()
            m = re.search(r"\[string\]\$EngineRoot\s*=\s*\"([^\"]+)\"", text)
            if m:
                found.append(m.group(1).replace("\\", "/"))
        except OSError:
            pass
    for drive in ("D:/ue", "D:/Epic Games", "C:/Program Files/Epic Games",
                  "E:/Epic Games", "F:/Epic Games", "E:/ue"):
        try:
            for name in os.listdir(drive):
                if name.startswith("UE_5"):
                    found.append(drive + "/" + name)
        except OSError:
            continue
    seen, out = set(), []
    for path in found:
        norm = os.path.normpath(path)
        if norm not in seen:
            seen.add(norm)
            out.append(norm)
    return out


def read(path):
    try:
        return open(path, "r", encoding="utf-8", errors="ignore").read()
    except OSError:
        return None


def check_needle(root, rel, needle):
    path = os.path.join(root, rel.replace("/", os.sep))
    text = read(path)
    if text is None:
        return False, "missing file " + rel
    if needle in text:
        return True, rel
    return False, "not found in " + rel


def check_cvar(root, cvar, rel):
    path = os.path.join(root, rel.replace("/", os.sep))
    text = read(path)
    if text is None:
        return False, "missing file " + rel
    # accept TEXT("name") and plain "name" registrations
    for needle in ('"%s"' % cvar, "'%s'" % cvar):
        if needle in text:
            return True, rel
    return False, "not registered in " + rel


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine-root", default=None)
    ap.add_argument("--project-root", default=DEFAULT_PROJECT)
    args = ap.parse_args()

    project_root = os.path.normpath(args.project_root)
    engine_root = None
    if args.engine_root:
        engine_root = os.path.normpath(args.engine_root)
    else:
        for cand in candidates_for_engine(project_root):
            if os.path.isfile(os.path.join(cand, "Engine", "Source", "Runtime", "Engine",
                                           "Private", "UnrealEngine.cpp")):
                engine_root = cand
                break

    failures = 0
    if engine_root is None:
        print("!! engine root not found; pass --engine-root <path to UE_5.x>")
        failures += 1
    else:
        print("engine : %s" % engine_root)
        print("project: %s" % project_root)
        print("\n== engine symbols ==")
        for label, rel, needle in ENGINE_CHECKS:
            ok, detail = check_needle(engine_root, rel, needle)
            failures += 0 if ok else 1
            print("  [%s] %-52s %s" % ("OK" if ok else "FAIL", label, "" if ok else detail))

        print("\n== engine cvars (the preset writes these) ==")
        for cvar, rel in ENGINE_CVARS:
            ok, detail = check_cvar(engine_root, cvar, rel)
            failures += 0 if ok else 1
            print("  [%s] %-46s %s" % ("OK" if ok else "FAIL", cvar, "" if ok else detail))

    print("\n== project cvars (documented / driven by the preset) ==")
    for cvar, rel in PROJECT_CHECKS:
        ok, detail = check_cvar(project_root, cvar, rel)
        failures += 0 if ok else 1
        print("  [%s] %-46s %s" % ("OK" if ok else "FAIL", cvar, "" if ok else detail))

    print("\n%s (%d failure(s))" % ("ALL CHECKS PASSED" if failures == 0 else "FAILURES", failures))
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
