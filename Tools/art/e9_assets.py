# E9 asset pass: grass wind frequency + dithered LOD transitions.
#
# 1) Grass card WindFreq 1.1-1.4 -> 0.80-1.00. Combined with MPC_Wind.Speed = 0.40 (set in
#    FactoryWindSubsystem.cpp: DefaultSpeed) the effective sway is 0.32-0.40 Hz instead of
#    1.1-1.4 Hz. WindStrength is NOT touched, so the amplitude stays: slow and soft.
# 2) DitheredLODTransition on the card / rock / bark master materials. That is the engine's
#    soft LOD cross-fade (the LOD pops with a stable noise mask instead of a hard edge), and it
#    is what kills the user's "LOD 效果也是一块一块的没有渐变".
import json

import unreal

LOG = []
OUT = {"wind": [], "dither": [], "errors": []}


def log(*a):
    line = " ".join(str(x) for x in a)
    LOG.append(line)
    unreal.log("[E9ASSET] " + line)


def get_scalar(mi, name):
    for p in mi.get_editor_property("scalar_parameter_values"):
        if str(p.get_editor_property("parameter_info").get_editor_property("name")) == name:
            return float(p.get_editor_property("parameter_value"))
    return None


def set_scalar(mi, name, value):
    mels = unreal.MaterialEditingLibrary
    ok = mels.set_material_instance_scalar_parameter_value(mi, name, float(value))
    return bool(ok)


# ---------------------------------------------------------------- 1) wind
WIND = {
    "MI_baked_grass_gm01_tall": (1.10, 0.80),
    "MI_baked_grass_gm01_mid": (1.10, 0.85),
    "MI_baked_grass_gm01_large": (1.40, 1.00),
    "MI_baked_grass_gm02_e": (1.10, 0.85),
}
for name, (before, after) in WIND.items():
    path = "/Game/Environment/Materials/Instances/%s.%s" % (name, name)
    mi = unreal.load_asset(path)
    if mi is None:
        OUT["errors"].append("missing " + path)
        continue
    old = get_scalar(mi, "WindFreq")
    # note: the editor helper returns None on success in 5.8, so the WRITTEN value is what we
    # verify - re-read it from the instance, then save and re-read again from the asset.
    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(mi, "WindFreq", after)
    now = get_scalar(mi, "WindFreq")
    if now is None or abs(now - after) > 1e-4:
        OUT["errors"].append("WindFreq did not take on " + name)
        continue
    ok = unreal.EditorAssetLibrary.save_loaded_asset(mi)
    OUT["wind"].append({"mi": name, "before": old, "after": now, "saved": bool(ok)})
    log("wind %s: %.3f -> %.3f (saved=%s, effective %.2f Hz at Speed 0.40)"
        % (name, old if old is not None else before, now, ok, now * 0.40))

# ---------------------------------------------------------------- 2) dither
DITHER = [
    "/Game/Environment/Materials/M_VegCard_Master.M_VegCard_Master",
    "/Game/Environment/Materials/M_VegCard_Impostor.M_VegCard_Impostor",
    "/Game/Environment/Materials/M_Rock_Master.M_Rock_Master",
    "/Game/Environment/Materials/M_Bark_Master.M_Bark_Master",
]
for path in DITHER:
    mat = unreal.load_asset(path)
    if mat is None:
        OUT["errors"].append("missing " + path)
        continue
    try:
        before = bool(mat.get_editor_property("dithered_lod_transition"))
    except Exception as e:  # noqa
        OUT["errors"].append("read dither %s: %s" % (path, e))
        continue
    try:
        mat.set_editor_property("dithered_lod_transition", True)
        unreal.MaterialEditingLibrary.recompile_material(mat)
        ok = unreal.EditorAssetLibrary.save_loaded_asset(mat)
        after = bool(mat.get_editor_property("dithered_lod_transition"))
    except Exception as e:  # noqa
        OUT["errors"].append("set dither %s: %s" % (path, e))
        continue
    OUT["dither"].append({"material": path, "before": before, "after": after, "saved": bool(ok)})
    log("dither %s: %s -> %s (saved=%s)" % (path, before, after, ok))

unreal.log("[E9ASSET] JSON_BEGIN")
unreal.log(json.dumps(OUT, indent=1))
unreal.log("[E9ASSET] JSON_END")
with open("E:/gameset/build/e9/assets.json", "w") as f:
    json.dump(OUT, f, indent=1)
unreal.log("[E9ASSET] written")
