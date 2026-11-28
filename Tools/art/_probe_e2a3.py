"""E2a probe 3: enum identifiers + cubemap class availability (never hardcode enums blind)."""
import json
import os

import unreal

OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe3.json"
DATA = {}


def enum_ids(name):
    try:
        cls = getattr(unreal, name)
    except Exception as exc:  # noqa: BLE001
        return {"missing": repr(exc)}
    out = {}
    try:
        for item in cls.__members__:
            out[item] = str(getattr(cls, item))
    except Exception as exc:  # noqa: BLE001
        out["error"] = repr(exc)
    return out


for name in ("TextureGroup", "TextureCompressionSettings", "TextureFilter", "TextureAddress",
             "TextureMipGenSettings", "MaterialSamplerType", "BlendMode", "MaterialShadingModel",
             "MaterialDomain", "MaterialProperty", "ColorSpace", "TextureCookPlatformTilingSettings",
             "MaterialExpressionEditorX"):
    DATA[name] = enum_ids(name)

DATA["has"] = {n: hasattr(unreal, n) for n in
               ("TextureCube", "Texture2D", "CubeTextureFactoryNew", "TextureFactory",
                "MaterialParameterCollection", "MaterialParameterCollectionFactoryNew",
                "MaterialParameterCollectionInstance", "MaterialInstanceConstantFactoryNew",
                "MaterialFactoryNew", "MaterialInstanceConstant", "StaticMesh", "MaterialEditingLibrary",
                "TextureImportSettings", "AssetImportTask")}
DATA["unreal_members_texture"] = [m for m in dir(unreal) if "Cube" in m][:40]
DATA["unreal_members_mpc"] = [m for m in dir(unreal) if "ParameterCollection" in m][:20]

with open(OUT, "w", encoding="utf-8") as handle:
    json.dump(DATA, handle, indent=1, ensure_ascii=False)
print("E2A-PROBE3 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
