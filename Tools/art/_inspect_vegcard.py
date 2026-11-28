"""E2a inspector: dump texture import settings + M_VegCard_Master graph facts.

Read-only. Run headless:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
    -script="E:/gameset/Tools/art/_inspect_vegcard.py" -unattended -nosplash -nullrhi
"""
import json

import unreal

OUT = {}


def tex_info(path):
    tex = unreal.load_asset(path)
    if tex is None:
        return {"loaded": False}
    info = {"loaded": True}
    for prop in ("srgb", "compression_settings", "compression_no_alpha", "filter",
                 "mip_gen_settings", "lod_group", "never_stream"):
        try:
            info[prop] = str(tex.get_editor_property(prop))
        except Exception as exc:  # noqa: BLE001
            info[prop] = "ERR:" + str(exc)[:80]
    return info


for suffix in ("D", "A", "N", "B"):
    OUT["tex_" + suffix] = tex_info(
        "/Game/Environment/Cards/T_baked_grass_gm01_tall_" + suffix)

mel = unreal.MaterialEditingLibrary
OUT["mel_methods"] = [m for m in dir(mel) if not m.startswith("_")]

mat = unreal.load_asset("/Game/Environment/Materials/M_VegCard_Master")
OUT["mat_loaded"] = bool(mat)

exprs = None
for candidate in ("get_material_expressions", "get_expressions"):
    if hasattr(mel, candidate):
        try:
            exprs = getattr(mel, candidate)(mat)
            OUT["expr_source"] = candidate
            break
        except Exception as exc:  # noqa: BLE001
            OUT["expr_error"] = candidate + ":" + str(exc)[:120]

if exprs:
    OUT["num_expressions"] = len(exprs)
    nodes = []
    for e in exprs:
        entry = {"class": str(e.get_class().get_name()), "name": str(e.get_name())}
        if isinstance(e, unreal.MaterialExpressionCustom):
            try:
                entry["code"] = e.get_editor_property("code")
            except Exception as exc:  # noqa: BLE001
                entry["code"] = "ERR:" + str(exc)[:60]
            try:
                pins = e.get_editor_property("inputs")
                names = []
                for pin in pins:
                    try:
                        names.append(pin.get_editor_property("input_name"))
                    except Exception:  # noqa: BLE001
                        names.append(repr(pin)[:40])
                entry["custom_inputs"] = names
            except Exception as exc:  # noqa: BLE001
                entry["custom_inputs"] = "ERR:" + str(exc)[:60]
        if hasattr(e, "parameter_name"):
            try:
                entry["parameter_name"] = str(e.parameter_name)
            except Exception:  # noqa: BLE001
                pass
        if not OUT.get("sample_dir") and isinstance(e, unreal.MaterialExpressionTextureSample):
            OUT["sample_dir"] = [m for m in dir(e) if "input" in m.lower() or "connect" in m.lower()]
        nodes.append(entry)
    OUT["nodes"] = nodes

print("E2A_INSPECT " + json.dumps(OUT, ensure_ascii=False, default=str))
