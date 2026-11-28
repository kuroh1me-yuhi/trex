"""E2a probe 4: enum member names via dir() + texture property availability."""
import json

import unreal

OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe4.json"
DATA = {}

for name in ("TextureGroup", "TextureCompressionSettings", "TextureFilter", "TextureAddress",
             "TextureMipGenSettings", "MaterialSamplerType", "BlendMode", "MaterialShadingModel",
             "MaterialDomain", "MaterialProperty", "MaterialInstanceBasePropertyOverrides"):
    try:
        cls = getattr(unreal, name)
        DATA[name] = sorted(m for m in dir(cls) if not m.startswith("_"))
    except Exception as exc:  # noqa: BLE001
        DATA[name] = ["MISSING " + repr(exc)]

# Do the texture properties exist at all (name check on the CDO)?
tex = unreal.load_asset("/Game/Realistic/Materials/HD/Textures/T_HD_Grass_Normal")
props = {}
if tex is not None:
    for prop in ("flip_green_channel", "max_texture_size", "mip_gen_settings", "address_x", "address_y",
                 "lod_group", "compression_settings", "srgb", "never_stream", "filter",
                 "compression_no_alpha", "virtual_texture_streaming", "num_mips", "lod_bias"):
        try:
            props[prop] = str(tex.get_editor_property(prop))
        except Exception as exc:  # noqa: BLE001
            props[prop] = "ERR " + repr(exc)
DATA["normal_tex_props"] = props

# MPC factory signature
try:
    mpc = unreal.MaterialParameterCollection()
    DATA["mpc_defaults"] = {
        "scalar_parameters": [str(x) for x in (mpc.get_editor_property("scalar_parameters") or [])],
        "vector_parameters": [str(x) for x in (mpc.get_editor_property("vector_parameters") or [])],
    }
except Exception as exc:  # noqa: BLE001
    DATA["mpc_defaults"] = repr(exc)

with open(OUT, "w", encoding="utf-8") as handle:
    json.dump(DATA, handle, indent=1, ensure_ascii=False)
print("E2A-PROBE4 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
