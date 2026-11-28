# -*- coding: utf-8 -*-
"""W5 · 只重导吉卜力 LUT（w5_build_assets.py 的 LUT 段单独跑，便于失败后重试）。"""
import json
import os
import traceback

import unreal

LUT_PNG = r"E:/gameset/ArtStaging/W5_LUT/T_LUT_E3_Flat_16.png"
LUT_PKG = "/Game/Environment/Textures/Atmosphere/LUT"
LUT_NAME = "T_LUT_E3_Flat"
EAL = unreal.EditorAssetLibrary
report = {"ok": True, "steps": [], "readback": {}}


def log(msg):
    report["steps"].append(str(msg))
    unreal.log("[W5LUT] " + str(msg))


def tex_group():
    for nm in ("TEXTUREGROUP_COLORLOOKUP", "COLORLOOKUP"):
        try:
            return getattr(unreal.TextureGroup, nm)
        except Exception:
            pass
    try:
        return unreal.TextureGroup["TEXTUREGROUP_COLORLOOKUP"]
    except Exception:
        return None


try:
    full = LUT_PKG + "/" + LUT_NAME
    if EAL.does_asset_exist(full):
        EAL.delete_asset(full)
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", LUT_PNG)
    task.set_editor_property("destination_path", LUT_PKG)
    task.set_editor_property("destination_name", LUT_NAME)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("automated", True)
    task.set_editor_property("save", True)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    tex = EAL.load_asset(full)
    if tex is None:
        report["ok"] = False
        log("FATAL: import produced no asset")
    else:
        want = {
            "srgb": False,
            "mip_gen_settings": unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS,
            "compression_settings": unreal.TextureCompressionSettings.TC_DEFAULT,
            "filter": unreal.TextureFilter.TF_BILINEAR,
            "address_x": unreal.TextureAddress.TA_CLAMP,
            "address_y": unreal.TextureAddress.TA_CLAMP,
            "never_stream": True,
        }
        grp = tex_group()
        if grp is not None:
            want["lod_group"] = grp
        for k, v in want.items():
            try:
                tex.set_editor_property(k, v)
            except Exception as exc:
                report["readback"][k] = "ERR " + str(exc)
        for k in want.keys():
            try:
                report["readback"][k] = str(tex.get_editor_property(k))
            except Exception:
                report["readback"][k] = "?"
        EAL.save_loaded_asset(tex, False)
        report["asset"] = full
        log("imported %s %s" % (full, json.dumps(report["readback"], ensure_ascii=False)))
except Exception:
    report["ok"] = False
    log("FATAL " + traceback.format_exc())

with open(r"E:/gameset/build/w5/lut.json", "w", encoding="utf-8") as f:
    json.dump(report, f, ensure_ascii=False, indent=1)
log("done")
