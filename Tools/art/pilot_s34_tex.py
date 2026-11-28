"""world - S34 pilot: import one 8K texture, measure asset size / time / VT / 4K rebuild."""
import json
import os
import time
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC = "G:/ResourceLibrary/materials/hd/rocky_terrain_02/rocky_terrain_02_diff_8k.jpg"
DEST = "/Game/Realistic/Materials/HD/_pilot"
NAME = "T_Pilot_Rock_Color"
OUT = PROJECT_DIR + "/build/s34/pilot.json"
T0 = time.time()
D = {"steps": [], "errors": []}


def log(m):
    print("S34PILOT " + str(m))


def step(name, ok, **kw):
    rec = {"step": name, "t": round(time.time() - T0, 2), "ok": bool(ok)}
    rec.update(kw)
    D["steps"].append(rec)
    log("%s ok=%s %s" % (name, ok, kw))


def asset_bytes(path):
    f = os.path.join(PROJECT_DIR, "Content", path.replace("/Game/", "").replace(".", "/", 0))
    return None


def content_file_size(pkg_path):
    # /Game/Realistic/... -> <project>/Content/Realistic/...
    rel = pkg_path.replace("/Game/", "").split(".")[0]
    f = os.path.join(PROJECT_DIR, "Content", rel + ".uasset")
    return os.path.getsize(f) if os.path.exists(f) else -1


def main():
    if not unreal.EditorAssetLibrary.does_directory_exist(DEST):
        unreal.EditorAssetLibrary.make_directory(DEST)
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", SRC)
    task.set_editor_property("destination_path", DEST)
    task.set_editor_property("destination_name", NAME)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    tex = unreal.load_asset(DEST + "/" + NAME)
    step("import", tex is not None, seconds=round(time.time() - T0, 2),
         size=content_file_size(DEST + "/" + NAME))
    if tex is None:
        raise RuntimeError("import returned no asset")

    def apply(**props):
        for k, v in props.items():
            try:
                tex.set_editor_property(k, v)
            except Exception as exc:  # noqa: BLE001
                D["errors"].append("%s: %r" % (k, exc))
        unreal.EditorAssetLibrary.save_loaded_asset(tex)
        return content_file_size(DEST + "/" + NAME)

    sz0 = content_file_size(DEST + "/" + NAME)
    step("settings", True,
         srgb=bool(tex.get_editor_property("srgb")),
         size=[int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())],
         file_bytes=sz0)
    t = time.time()
    sz_2048 = apply(max_texture_size=2048)
    step("rebuild_to_2048", True, seconds=round(time.time() - t, 2), file_bytes=sz_2048,
         size=[int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())])
    t = time.time()
    sz_4096 = apply(max_texture_size=4096)
    step("rebuild_to_4096", True, seconds=round(time.time() - t, 2), file_bytes=sz_4096,
         size=[int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())])
    t = time.time()
    try:
        tex.set_editor_property("virtual_texture_streaming", True)
        unreal.EditorAssetLibrary.save_loaded_asset(tex)
        step("vt_on", bool(tex.get_editor_property("virtual_texture_streaming")),
             seconds=round(time.time() - t, 2), file_bytes=content_file_size(DEST + "/" + NAME))
        tex.set_editor_property("virtual_texture_streaming", False)
        unreal.EditorAssetLibrary.save_loaded_asset(tex)
    except Exception as exc:  # noqa: BLE001
        D["errors"].append("vt: %r" % (exc,))
        step("vt_on", False, err=repr(exc))
    # restore full 8K
    t = time.time()
    sz_8192 = apply(max_texture_size=8192)
    step("restore_8192", True, seconds=round(time.time() - t, 2), file_bytes=sz_8192,
         size=[int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())])
    D["disk_content_bytes_before_cleanup"] = sz_8192
    # cleanup pilot asset + folder
    pil = unreal.load_asset(DEST + "/" + NAME)
    if pil:
        unreal.EditorAssetLibrary.delete_loaded_asset(pil)
    unreal.EditorAssetLibrary.delete_directory(DEST)
    step("cleanup", not unreal.EditorAssetLibrary.does_directory_exist(DEST))


try:
    main()
except Exception:
    D["errors"].append(traceback.format_exc())
    log("FATAL " + traceback.format_exc())
finally:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as h:
        json.dump(D, h, indent=2, ensure_ascii=False)
    log("total %.1fs" % (time.time() - T0))
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass
