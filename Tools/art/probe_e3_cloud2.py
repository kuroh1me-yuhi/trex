"""world - E3: dump the scalar/vector/texture parameters of the engine volumetric-cloud material.

Read-only follow-up to probe_e3_cloud.py (which used the wrong MaterialEditingLibrary signatures
in UE 5.8: get_*_parameter_names() take only the material).

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=E:/gameset/Tools/art/probe_e3_cloud2.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e3/probe_cloud2.log
"""
import unreal

MATERIAL = "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud"
INSTANCE = "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst"


def log(msg):
    text = "E3_PROBE2 " + str(msg)
    print(text)
    unreal.log(text)


def dump_params(path):
    asset = unreal.load_asset(path)
    if asset is None:
        log(f"missing {path}")
        return None
    log(f"==== {path} class={asset.get_class().get_name()} ====")
    mel = unreal.MaterialEditingLibrary
    for kind, getter, default_getter in (
        ("scalar", "get_scalar_parameter_names", "get_material_default_scalar_parameter_value"),
        ("vector", "get_vector_parameter_names", "get_material_default_vector_parameter_value"),
        ("texture", "get_texture_parameter_names", "get_material_default_texture_parameter_value"),
    ):
        try:
            names = getattr(mel, getter)(asset)
        except Exception as exc:  # noqa: BLE001
            log(f"{kind}: list failed {exc}")
            continue
        log(f"{kind} count={len(names)}")
        for name in names:
            value_text = "?"
            try:
                value = getattr(mel, default_getter)(asset, name)
                if hasattr(value, "get_path_name"):
                    value_text = value.get_path_name()
                else:
                    value_text = str(value)
            except Exception as exc:  # noqa: BLE001
                value_text = f"<{exc}>"
            log(f"  {kind} {name} = {value_text}")
    return asset


def dump_textures_used(path):
    asset = unreal.load_asset(path)
    if asset is None:
        return
    mel = unreal.MaterialEditingLibrary
    try:
        expressions = mel.get_material_expressions(asset)
    except Exception as exc:  # noqa: BLE001
        log(f"expressions failed {exc}")
        return
    for expr in expressions:
        cls = expr.get_class().get_name()
        if "Texture" not in cls:
            continue
        try:
            texture = expr.get_editor_property("texture")
        except Exception:  # noqa: BLE001
            continue
        name = expr.get_name()
        log(f"  texsample {name} ({cls}) -> {texture.get_path_name() if texture else None}")


def dump_instance():
    mi = unreal.load_asset(INSTANCE)
    if mi is None:
        log(f"missing {INSTANCE}")
        return
    parent = mi.get_editor_property("parent")
    log(f"==== instance {INSTANCE} parent={parent.get_path_name() if parent else None} ====")
    mel = unreal.MaterialEditingLibrary
    for kind, getter, value_getter in (
        ("scalar", "get_scalar_parameter_names", "get_material_instance_scalar_parameter_value"),
        ("vector", "get_vector_parameter_names", "get_material_instance_vector_parameter_value"),
        ("texture", "get_texture_parameter_names", "get_material_instance_texture_parameter_value"),
    ):
        try:
            names = getattr(mel, getter)(parent)
        except Exception as exc:  # noqa: BLE001
            log(f"instance {kind} list failed {exc}")
            continue
        for name in names:
            try:
                value = getattr(mel, value_getter)(mi, unreal.MaterialParameterInfo(name))
                text = value.get_path_name() if hasattr(value, "get_path_name") else str(value)
                log(f"  override {kind} {name} = {text}")
            except Exception as exc:  # noqa: BLE001
                log(f"  override {kind} {name} <{exc}>")


dump_params(MATERIAL)
dump_textures_used(MATERIAL)
dump_instance()
log("done")
