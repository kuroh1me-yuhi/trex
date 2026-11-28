"""world - E3: inspect the engine volumetric-cloud material + post-process LUT path.

Read-only. Prints, for /Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud and its
instance:
  * scalar / vector / texture parameters (name + default)
  * every expression node with its class, name and the texture it references
so the E3 cloud material can be rebuilt on OUR S48 masks by node edit instead of guesswork.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/probe_e3_cloud.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e3/probe_cloud.log
"""
import unreal

MAT_PATHS = [
    "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud",
    "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst",
]


def log(msg):
    text = "E3_PROBE " + str(msg)
    print(text)
    unreal.log(text)


def dump_material(path):
    mat = unreal.load_asset(path)
    if mat is None:
        log(f"missing: {path}")
        return
    log(f"==== {path} class={mat.get_class().get_name()} ====")
    try:
        log(f"domain={mat.get_editor_property('material_domain')} "
            f"shading={mat.get_editor_property('shading_model')} "
            f"blend={mat.get_editor_property('blend_mode')}")
    except Exception as exc:  # noqa: BLE001
        log(f"domain read failed: {exc}")

    mel = unreal.MaterialEditingLibrary
    try:
        params = mel.get_scalar_parameter_names(mat, only_used_by_instance=False)
        defaults = []
        for name in params:
            try:
                value = mel.get_material_default_scalar_parameter_value(mat, name)
            except Exception:  # noqa: BLE001
                value = "?"
            defaults.append(f"{name}={value}")
        log("scalars: " + ", ".join(defaults))
    except Exception as exc:  # noqa: BLE001
        log(f"scalar params failed: {exc}")
    try:
        log("vectors: " + ", ".join(mel.get_vector_parameter_names(mat, only_used_by_instance=False)))
    except Exception as exc:  # noqa: BLE001
        log(f"vector params failed: {exc}")
    try:
        tex = mel.get_texture_parameter_names(mat, only_used_by_instance=False)
        log("textures: " + ", ".join(tex))
        for name in tex:
            try:
                value = mel.get_material_default_texture_parameter_value(mat, name)
                log(f"  tex {name} default={value.get_path_name() if value else None}")
            except Exception as exc:  # noqa: BLE001
                log(f"  tex {name} default read failed: {exc}")
    except Exception as exc:  # noqa: BLE001
        log(f"texture params failed: {exc}")

    # expression dump
    try:
        library = unreal.MaterialEditingLibrary
        expressions = library.get_material_expressions(mat)
        log(f"expressions: {len(expressions)}")
        for expr in expressions:
            cls = expr.get_class().get_name()
            name = expr.get_name()
            extra = ""
            for prop in ("texture", "parameter_name", "parameter_name"):
                try:
                    value = expr.get_editor_property(prop)
                except Exception:  # noqa: BLE001
                    continue
                if value is None:
                    continue
                if hasattr(value, "get_path_name"):
                    extra += f" {prop}={value.get_path_name()}"
                else:
                    extra += f" {prop}={value}"
            try:
                extra += f" desc={expr.get_editor_property('desc')}"
            except Exception:  # noqa: BLE001
                pass
            try:
                extra += f" color={expr.get_editor_property('material_expression_editor_x')}"
            except Exception:  # noqa: BLE001
                pass
            log(f"  expr {cls} '{name}'{extra}")
    except Exception as exc:  # noqa: BLE001
        log(f"expression dump failed: {exc}")


def dump_instance(path):
    mi = unreal.load_asset(path)
    if mi is None:
        log(f"missing: {path}")
        return
    log(f"==== {path} class={mi.get_class().get_name()} parent={mi.get_editor_property('parent')} ====")
    try:
        overrides = unreal.MaterialEditingLibrary.get_scalar_parameter_names(
            mi.get_editor_property("parent"), only_used_by_instance=True)
        for name in overrides:
            try:
                value = unreal.MaterialEditingLibrary.get_material_instance_scalar_parameter_value(
                    mi, unreal.MaterialParameterInfo(name))
                log(f"  scalar {name} = {value}")
            except Exception as exc:  # noqa: BLE001
                log(f"  scalar {name} read failed: {exc}")
    except Exception as exc:  # noqa: BLE001
        log(f"instance params failed: {exc}")


for path in MAT_PATHS:
    dump_material(path)
    dump_instance(path)
log("done")
