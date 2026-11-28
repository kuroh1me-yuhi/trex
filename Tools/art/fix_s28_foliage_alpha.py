# S28: replace the missing-alpha OpacityMask on foliage materials with a
# luminance/max-RGB cutout derived from the imported diffuse texture.
# Poly Haven's 2K JPGs have no alpha channel (S20.1 known issue); their leaf/grass
# cards use a black background, so max(R,G,B) with a small threshold is the mask.
import json
import os

import unreal

ROOT = "/Game/Realistic/Materials/S28"
OUT = "E:/gameset/build/s28/foliage_alpha_fix.json"
R = {"fixed": [], "errors": []}


def mel():
    return unreal.MaterialEditingLibrary


def connect(src, dst, src_out="", dst_index=0):
    names = mel().get_material_expression_input_names(dst)
    name = str(names[dst_index])
    if not mel().connect_material_expressions(src, src_out, dst, name):
        raise RuntimeError("connect failed %s -> %s.%s" % (src.get_name(), dst.get_name(), name))


def add(mat, cls, x, y):
    node = mel().create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create failed " + cls)
    return node


def mask(mat, src, channel, x, y):
    node = add(mat, unreal.MaterialExpressionComponentMask, x, y)
    for c in ("r", "g", "b", "a"):
        node.set_editor_property(c, c == channel)
    connect(src, node)
    return node


def max2(mat, a, b, x, y):
    node = add(mat, unreal.MaterialExpressionMax, x, y)
    connect(a, node, "", 0)
    connect(b, node, "", 1)
    return node


def sub_const(mat, src, value, x, y):
    node = add(mat, unreal.MaterialExpressionSubtract, x, y)
    node.set_editor_property("const_b", float(value))
    connect(src, node, "", 0)
    return node


def mul_const(mat, src, value, x, y):
    node = add(mat, unreal.MaterialExpressionMultiply, x, y)
    node.set_editor_property("const_b", float(value))
    connect(src, node, "", 0)
    return node


def sat(mat, src, x, y):
    node = add(mat, unreal.MaterialExpressionSaturate, x, y)
    connect(src, node)
    return node


def base_sample(mat):
    for e in mel().get_material_expressions(mat):
        if "TextureSample" in e.get_class().get_name():
            try:
                if str(e.get_editor_property("parameter_name")) == "BaseColorTexture":
                    return e
            except Exception:
                pass
    return None


def is_foliage(name):
    low = name.lower()
    return ("leaf" in low) or ("leaves" in low) or ("grass" in low) or ("fern" in low)


for path in sorted(set(unreal.EditorAssetLibrary.list_assets(ROOT, recursive=False, include_folder=False) or [])):
    mat = unreal.load_asset(path)
    if not isinstance(mat, unreal.Material) or not is_foliage(mat.get_name()):
        continue
    try:
        base = base_sample(mat)
        if base is None:
            raise RuntimeError("no BaseColorTexture")
        # Remove the old opacity sample (it sampled the missing alpha channel).
        for e in list(mel().get_material_expressions(mat)):
            if "TextureSample" in e.get_class().get_name():
                try:
                    if str(e.get_editor_property("parameter_name")) == "OpacityTexture":
                        mel().delete_material_expression(mat, e)
                        break
                except Exception:
                    pass
        r = mask(mat, base, "r", 300, 900)
        g = mask(mat, base, "g", 300, 1000)
        b = mask(mat, base, "b", 300, 1100)
        mx = max2(mat, max2(mat, r, g, 300, 950), b, 450, 1000)
        cut = sat(mat, mul_const(mat, sub_const(mat, mx, 0.02, 600, 1000), 6.0, 750, 1000), 900, 1000)
        mel().connect_material_property(cut, "", unreal.MaterialProperty.MP_OPACITY_MASK)
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        mat.set_editor_property("two_sided", True)
        mat.set_editor_property("opacity_mask_clip_value", 0.25)
        mat.set_editor_property("used_with_static_mesh", True)
        mat.set_editor_property("used_with_instanced_static_meshes", True)
        mel().recompile_material(mat)
        unreal.EditorAssetLibrary.save_loaded_asset(mat)
        R["fixed"].append(mat.get_name())
        print("S28A fixed", mat.get_name())
    except Exception as exc:  # noqa: BLE001
        R["errors"].append("%s: %r" % (mat.get_name(), exc))
        print("S28A error", mat.get_name(), exc)

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8") as handle:
    json.dump(R, handle, indent=2, ensure_ascii=False)
print("S28_FOLIAGE_ALPHA fixed=%d errors=%d" % (len(R["fixed"]), len(R["errors"])))
unreal.SystemLibrary.quit_editor()
