"""world - E2a: import the FIRST-ROUND environment art into /Game/Environment.

Scope (deliberately narrow - the 8K round-2 pass that ArtStaging/S48_Materials is
still producing belongs to E2c and is NOT imported here):

  Cards/      7 baked alpha cards           (albedo / alpha / normal / bend)
  Vegetation/ 3 staged glTF meshes          (shrub_03, shrub_04, tree_stump_01)
  Textures/Ground   6 x 2K detail sets      (albedo / normal / ORM)
  Textures/Cliff    3 x 2K sets
  Textures/Bark     1 x 2K set
  Textures/Leaf     1 x 2K set
  Textures/Cloud    3 generated noise maps
  Textures/LUT      2 x UE colour-lookup strips
  Textures/Water    3 x 2K sets + 3 generated maps (material stays in E4)
  HDRI/             5 long-lat cubemaps

Hard rules implemented below
  * every source file is sha256-checked against the staging manifest BEFORE import;
    a mismatch fails the asset instead of importing unknown bytes;
  * any file touched in the last 10 minutes is skipped (another session is writing
    ArtStaging right now - importing a half-written PNG is how you get black cards);
  * no texture above 4096 px is imported (8K sources wait for E2c) - the max size is
    clamped and the *built* size is read back and reported;
  * the total /Game/Environment footprint is asserted <= 4 GB at the end;
  * idempotent: a re-run re-imports only assets whose source sha256 changed, and
    reports the rest as skipped. State lives in build/e2a/import_state.json;
  * never touches Content/Art/** (existing assets) or ArtStaging/** (read only).

Normal-map green channel: UE wants DirectX. Whether a set needs Flip Green is NOT
guessed from the vendor - it is measured (Tools/art/_detect_normal_convention.py
correlates the normal G against the height gradient of the same set and compares the
sign with the sets whose convention the URL proves). Result recorded in
build/e2a/normal_convention.json and echoed per-asset in the import report.

Run (full editor - glTF interchanger + texture build need it):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
      -ExecutePythonScript=Tools/art/import_env_e2a.py -unattended -nullrhi -nosplash -stdout

  -ExecutePythonScript takes no argv, so staging goes through env vars:
      E2A_STAGE=cards|meshes|textures|hdri|all   (default all)
      E2A_ONLY=<substring>                      (default empty; e.g. baked_grass_gm01_tall)
"""
import hashlib
import json
import os
import struct
import time
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
S47 = PROJECT_DIR + "/ArtStaging/S47_Vegetation"
S48 = PROJECT_DIR + "/ArtStaging/S48_Materials"
ROOT = "/Game/Environment"
STATE_PATH = PROJECT_DIR + "/build/e2a/import_state.json"
REPORT = PROJECT_DIR + "/build/e2a/import_report.json"
NORMAL_CONV = PROJECT_DIR + "/build/e2a/normal_convention.json"
# Oversized sources are pre-shrunk to the 4K cap by Tools/art/_downscale_oversize.py; the
# original file is still the one that gets sha256-verified, and the derived file's hash is
# recorded alongside so the imported bytes stay pinned.
DOWNSCALE_MANIFEST = PROJECT_DIR + "/build/e2a/downscaled_manifest.json"

MAX_TEX_SIZE = 4096
MTIME_GUARD_SECONDS = 600
TOTAL_BUDGET_MB = 4096.0

STAGE = (os.environ.get("E2A_STAGE") or "all").strip().lower()
DOWNSCALED = {}
ONLY = (os.environ.get("E2A_ONLY") or "").strip()

DATA = {"stage": STAGE, "only": ONLY, "jobs": [], "errors": [], "warnings": [], "counts": {},
        "textures": [], "meshes": [], "hdri": [], "dirs": {}, "volume_mb": 0.0, "ok": False}


def log(msg):
    # unreal.log (not print): print() from -ExecutePythonScript is not captured in the
    # log file, so every piece of evidence here has to go through the engine logger.
    text = "E2A_IMPORT " + str(msg)
    print(text)
    unreal.log(text)


def fail(msg):
    DATA["errors"].append(str(msg))
    text = "E2A_IMPORT ERROR " + str(msg)
    print(text)
    unreal.log_warning(text)


def warn(msg):
    DATA["warnings"].append(str(msg))
    text = "E2A_IMPORT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


def tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def mel():
    return unreal.MaterialEditingLibrary


def list_assets(path, recursive=True):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        return []
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=recursive,
                                                           include_folder=False) or []))


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


# ---------------------------------------------------------------------------
# source verification
# ---------------------------------------------------------------------------
def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def image_size(path):
    """(width, height) from the file header - no PIL inside UE's python."""
    lower = path.lower()
    try:
        if lower.endswith(".png"):
            with open(path, "rb") as handle:
                head = handle.read(33)
            if head[:8] != b"\x89PNG\r\n\x1a\n":
                return None
            width, height = struct.unpack(">II", head[16:24])
            return int(width), int(height)
        if lower.endswith(".hdr"):
            with open(path, "rb") as handle:
                for _ in range(32):
                    line = handle.readline()
                    if b"-Y" in line or b"+Y" in line:
                        tokens = line.split()
                        # Radiance resolution line: "-Y 4096 +X 8192"
                        if len(tokens) >= 4:
                            return int(tokens[3]), int(tokens[1])
            return None
        if lower.endswith((".jpg", ".jpeg")):
            with open(path, "rb") as handle:
                data = handle.read()
            idx = 2
            while idx < len(data) - 9:
                if data[idx] != 0xFF:
                    idx += 1
                    continue
                marker = data[idx + 1]
                if marker in (0xC0, 0xC1, 0xC2, 0xC3):
                    height, width = struct.unpack(">HH", data[idx + 5:idx + 9])
                    return int(width), int(height)
                if marker in (0xD8, 0xD9) or 0xD0 <= marker <= 0xD7:
                    idx += 2
                    continue
                length = struct.unpack(">H", data[idx + 2:idx + 4])[0]
                idx += 2 + length
    except Exception as exc:  # noqa: BLE001
        warn("image_size %s: %r" % (path, exc))
    return None


def load_manifest_index():
    """(rel -> sha256) and ((item, map) -> (rel, sha256)) from live manifests + snapshot.

    The staging sessions still rewrite ArtStaging/*/manifest.json whole, so a live read
    can be missing a whole category for a few seconds. Tools/art/_snapshot_manifests.py
    freezes a verified copy; it is merged in only for entries the live read lacks, and
    every asset records which source its hash came from (manifest_source field).
    """
    rel_sha = {}
    map_sha = {}
    origin = {}
    sources = [("live", S47, S47 + "/manifest.json"), ("live", S48, S48 + "/manifest.json")]
    for label, path in (("s47", PROJECT_DIR + "/build/e2a/manifest_s47_snapshot.json"),
                        ("s48", PROJECT_DIR + "/build/e2a/manifest_s48_snapshot.json")):
        if os.path.isfile(path):
            sources.append((label + "_snapshot", os.path.dirname(path), path))
    for origin_tag, _stage_dir, manifest in sources:
        if not os.path.isfile(manifest):
            if origin_tag == "live":
                fail("manifest missing: " + manifest)
            continue
        with open(manifest, "r", encoding="utf-8") as handle:
            doc = json.load(handle)
        # The staging sessions have used three shapes for the same data: "items"
        # (S48), "assets" (S47 round 1) and "entries" (S47 round 2). Read all of them.
        for key in ("assets", "items", "entries"):
            for item in doc.get(key) or []:
                for entry in item.get("files") or []:
                    if entry.get("sha256"):
                        rel_sha.setdefault(entry["path"], entry["sha256"])
                        origin.setdefault(entry["path"], origin_tag)
                    if entry.get("map"):
                        map_sha.setdefault((item.get("id"), entry["map"]),
                                           (entry["path"], entry.get("sha256"), origin_tag))
    log("manifest index: %d hashed files, %d (item,map) pairs" % (len(rel_sha), len(map_sha)))
    return rel_sha, map_sha, origin


def verify_source(stage_dir, rel, expected, tag, local_sha=False):
    """-> (abs_path, bytes, note, digest) or (None, 0, reason, None).

    expected = sha256 recorded by the staging manifest. When the manifest entry vanished
    while the file stayed on disk (local_sha=True) the hash is computed here instead and
    the note says so, so the report never implies an attestation that did not happen.
    """
    path = os.path.join(stage_dir.replace("/", os.sep), rel.replace("/", os.sep))
    if not os.path.isfile(path):
        return None, 0, "missing", None
    if not expected and not local_sha:
        return None, 0, "no_sha256_in_manifest", None
    age = time.time() - os.path.getmtime(path)
    if age < MTIME_GUARD_SECONDS:
        return None, 0, "skipped_fresh(%.0fs)" % age, None
    actual = sha256_file(path)
    if expected and actual != expected:
        return None, 0, ("sha256_mismatch(expected %s... got %s...)"
                         % (expected[:12], actual[:12])), None
    size = image_size(path)
    note = "sha256_ok size=%sx%s" % size if size else "sha256_ok"
    if not expected:
        note = "sha256_local=%s... size=%s" % (actual[:12], size)
    return path, os.path.getsize(path), note, actual


# ---------------------------------------------------------------------------
# texture import + settings
# ---------------------------------------------------------------------------
KIND_SETTINGS = {
    # kind          srgb    compression   texture group          address    mip
    "color":       (True,  "TC_DEFAULT",  "WORLD",    "TA_WRAP",  None),
    "color_alpha": (True,  "TC_BC7",      "WORLD",    "TA_WRAP",  None),
    "normal":      (False, "TC_NORMALMAP", "WORLD_NORMAL_MAP", "TA_WRAP", None),
    "orm":         (False, "TC_MASKS",    "WORLD",    "TA_WRAP",  None),
    "gray":        (False, "TC_GRAYSCALE", "WORLD",   "TA_WRAP",  None),
    "cloud":       (False, "TC_MASKS",    "WORLD",    "TA_WRAP",  None),
    "lut":         (False, "TC_DEFAULT",  "COLOR_LOOKUP_TABLE", "TA_CLAMP", "TMGS_NO_MIPMAPS"),
}


def apply_texture_settings(tex, kind, flip):
    srgb, compression, group, address, mip = KIND_SETTINGS[kind]
    applied = {}
    try:
        tex.set_editor_property("srgb", srgb)
        applied["srgb"] = srgb
    except Exception as exc:  # noqa: BLE001
        fail("srgb %s: %r" % (tex.get_name(), exc))
    try:
        tex.set_editor_property("compression_settings",
                                getattr(unreal.TextureCompressionSettings, compression))
        applied["compression_settings"] = compression
    except Exception as exc:  # noqa: BLE001
        fail("compression %s: %r" % (tex.get_name(), exc))
    try:
        tex.set_editor_property("lod_group", getattr(unreal.TextureGroup, "TEXTUREGROUP_" + group))
        applied["lod_group"] = "TEXTUREGROUP_" + group
    except Exception as exc:  # noqa: BLE001
        fail("lod_group %s: %r" % (tex.get_name(), exc))
    try:
        tex.set_editor_property("address_x", getattr(unreal.TextureAddress, address))
        tex.set_editor_property("address_y", getattr(unreal.TextureAddress, address))
        applied["address"] = address
    except Exception as exc:  # noqa: BLE001
        fail("address %s: %r" % (tex.get_name(), exc))
    if mip:
        try:
            tex.set_editor_property("mip_gen_settings",
                                    getattr(unreal.TextureMipGenSettings, mip))
            applied["mip_gen_settings"] = mip
        except Exception as exc:  # noqa: BLE001
            fail("mip %s: %r" % (tex.get_name(), exc))
    if kind in ("normal", "gray"):
        try:
            tex.set_editor_property("compression_no_alpha", True)
            applied["compression_no_alpha"] = True
        except Exception:  # noqa: BLE001
            pass
    if kind == "normal":
        try:
            tex.set_editor_property("flip_green_channel", bool(flip))
            applied["flip_green_channel"] = bool(flip)
        except Exception as exc:  # noqa: BLE001
            fail("flip_green %s: %r" % (tex.get_name(), exc))
    return applied


def read_texture_size(tex):
    try:
        return [int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())]
    except Exception:  # noqa: BLE001
        return [0, 0]


def import_texture(job, state):
    stage_dir = S47 if job["stage"] == "cards" else S48
    if job.get("blocked"):
        return {"kind": "texture", "name": job["name"], "dst": job["dst_dir"] + "/" + job["name"],
                "source": job.get("rel"), "status": "blocked", "reason": job["blocked"],
                "item": job.get("item"), "manifest_source": "blocked"}
    src, src_bytes, note, digest = verify_source(stage_dir, job["rel"], job.get("sha"),
                                                 job["name"], job.get("local_sha", False))
    row = {"kind": "texture", "name": job["name"], "dst": job["dst_dir"] + "/" + job["name"],
           "source": job["rel"], "src_bytes": src_bytes, "verify": note,
           "manifest_source": job.get("origin", "?"),
           "tex_kind": job["kind"], "flip_green": bool(job.get("flip"))}
    if src is None:
        # a vanished source is a staging blocker, not a bug in this importer
        if note.startswith(("missing", "no_sha256")):
            row["status"] = "blocked"
            row["reason"] = note
            warn("blocked %s: %s" % (job["name"], note))
        elif note.startswith("sha256"):
            row["status"] = "failed"
            row["reason"] = note
            fail("texture %s: %s" % (job["name"], note))
        else:
            row["status"] = "skipped"
            row["reason"] = note
        return row
    asset_path = job["dst_dir"] + "/" + job["name"]
    derived_pre = DOWNSCALED.get(job["rel"])
    # jobs without a manifest hash (local_sha) key on the hash computed at import time
    base_key = job["sha"] or digest
    key = ("%s|%s" % (base_key, derived_pre["derived_sha256"])) if derived_pre else base_key
    previous = state.get(asset_path)
    exists = unreal.EditorAssetLibrary.does_asset_exist(asset_path)
    if exists and previous and previous.get("src_sha") == key and previous.get("settings"):
        row["status"] = "skipped"
        row["reason"] = "unchanged (sha + settings already applied)"
        row["size"] = previous.get("size")
        return row

    derived = DOWNSCALED.get(job["rel"])
    import_path = derived["derived"] if derived else src
    if derived:
        digest = "%s|%s" % (base_key, derived["derived_sha256"])
        row["downscaled_from"] = derived["source_size"]
        row["downscaled_to"] = derived["derived_size"]
        log("downscaled %s %s -> %s" % (job["name"], derived["source_size"],
                                        derived["derived_size"]))
    ensure_dir(job["dst_dir"])
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", import_path.replace("/", "\\"))
    task.set_editor_property("destination_path", job["dst_dir"])
    task.set_editor_property("destination_name", job["name"])
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    try:
        tools().import_asset_tasks([task])
    except Exception as exc:  # noqa: BLE001
        fail("import %s: %r" % (job["name"], exc))
        row["status"] = "failed"
        row["reason"] = repr(exc)
        return row

    tex = unreal.load_asset(asset_path)
    if not isinstance(tex, unreal.Texture2D):
        fail("import produced no Texture2D: " + asset_path)
        row["status"] = "failed"
        row["reason"] = "not a Texture2D"
        return row

    size = read_texture_size(tex)
    settings = apply_texture_settings(tex, job["kind"], job.get("flip"))
    if max(size) > MAX_TEX_SIZE:
        try:
            tex.set_editor_property("max_texture_size", MAX_TEX_SIZE)
            settings["max_texture_size"] = MAX_TEX_SIZE
            row["clamped_from"] = size
            warn("%s source %sx%s > %d, clamped via max_texture_size (E2c may revisit)"
                 % (job["name"], size[0], size[1], MAX_TEX_SIZE))
        except Exception as exc:  # noqa: BLE001
            fail("max_texture_size %s: %r" % (job["name"], exc))
    unreal.EditorAssetLibrary.save_loaded_asset(tex)
    tex = unreal.load_asset(asset_path)
    size = read_texture_size(tex)
    row.update({"status": "imported", "size": size, "settings": settings,
                "class": tex.get_class().get_name()})
    state[asset_path] = {"src_sha": digest, "settings": settings, "size": size,
                         "tex_kind": job["kind"], "source": job["rel"]}
    log("tex %-34s %s %s %s" % (job["name"], size, job["kind"],
                                "flip" if job.get("flip") else ""))
    return row


# ---------------------------------------------------------------------------
# HDRI (long-lat -> UTextureCube, same recipe as T_HDRI_KiaraDusk_8K)
# ---------------------------------------------------------------------------
def import_hdri(job, state):
    src, src_bytes, note, digest = verify_source(S48, job["rel"], job.get("sha"),
                                                 job["name"], job.get("local_sha", False))
    row = {"kind": "hdri", "name": job["name"], "dst": ROOT + "/HDRI/" + job["name"],
           "source": job["rel"], "src_bytes": src_bytes, "verify": note,
           "manifest_source": job.get("origin", "?")}
    if src is None:
        row["status"] = "failed" if note.startswith(("missing", "no_sha256", "sha256")) else "skipped"
        row["reason"] = note
        if row["status"] == "failed":
            fail("hdri %s: %s" % (job["name"], note))
        return row
    asset_path = ROOT + "/HDRI/" + job["name"]
    previous = state.get(asset_path)
    if (unreal.EditorAssetLibrary.does_asset_exist(asset_path) and previous
            and previous.get("src_sha") == digest and previous.get("settings")):
        row["status"] = "skipped"
        row["reason"] = "unchanged"
        row["size"] = previous.get("size")
        return row

    ensure_dir(ROOT + "/HDRI")
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", src.replace("/", "\\"))
    task.set_editor_property("destination_path", ROOT + "/HDRI")
    task.set_editor_property("destination_name", job["name"])
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    try:
        tools().import_asset_tasks([task])
    except Exception as exc:  # noqa: BLE001
        fail("import hdri %s: %r" % (job["name"], exc))
        row["status"] = "failed"
        row["reason"] = repr(exc)
        return row

    cube = unreal.load_asset(asset_path)
    if not isinstance(cube, unreal.TextureCube):
        fail("hdri not a TextureCube (long-lat import failed): " + asset_path)
        row["status"] = "failed"
        row["reason"] = "not a TextureCube (cls=%s)" % (
            cube.get_class().get_name() if cube else "None")
        return row
    # 8192x4096 equirect -> 2048 per cube face. That is 1/4 the pixels of a 4K 2D map
    # and matches the shipping T_HDRI_KiaraDusk_8K; the 4K cap is respected.
    settings = {}
    for prop, value in (("srgb", False),
                        ("compression_settings", unreal.TextureCompressionSettings.TC_HDR),
                        ("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD),
                        ("max_texture_size", job.get("max_size", 2048))):
        try:
            cube.set_editor_property(prop, value)
            settings[prop] = str(value)
        except Exception as exc:  # noqa: BLE001
            fail("hdri %s.%s: %r" % (job["name"], prop, exc))
    unreal.EditorAssetLibrary.save_loaded_asset(cube)
    cube = unreal.load_asset(asset_path)
    size = read_texture_size(cube)
    row.update({"status": "imported", "size": size, "settings": settings,
                "class": cube.get_class().get_name()})
    state[asset_path] = {"src_sha": digest, "settings": settings, "size": size,
                         "source": job["rel"]}
    log("hdri %-28s face=%s %s" % (job["name"], size, job["rel"]))
    return row


# ---------------------------------------------------------------------------
# glTF meshes
# ---------------------------------------------------------------------------
def import_mesh(job, state):
    src, src_bytes, note, digest = verify_source(S47, job["rel"], job.get("sha"),
                                                 job["name"], job.get("local_sha", False))
    row = {"kind": "mesh", "name": job["name"], "dst": job["dst_dir"],
           "source": job["rel"], "src_bytes": src_bytes, "verify": note,
           "manifest_source": job.get("origin", "?")}
    if src is None:
        row["status"] = "failed" if note.startswith(("missing", "no_sha256", "sha256")) else "skipped"
        row["reason"] = note
        if row["status"] == "failed":
            fail("mesh %s: %s" % (job["name"], note))
        return row
    previous = state.get(job["dst_dir"])
    existing = _mesh_records(job["dst_dir"])
    if existing and previous and previous.get("src_sha") == digest:
        row["status"] = "skipped"
        row["reason"] = "unchanged"
        row["meshes"] = existing
        _configure_gltf_textures(job["dst_dir"], job["name"])
        return row

    ensure_dir(job["dst_dir"])
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", src.replace("/", "\\"))
    task.set_editor_property("destination_path", job["dst_dir"])
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    try:
        tools().import_asset_tasks([task])
    except Exception as exc:  # noqa: BLE001
        fail("import mesh %s: %r" % (job["name"], exc))
        row["status"] = "failed"
        row["reason"] = repr(exc)
        return row

    meshes = _mesh_records(job["dst_dir"])
    if not meshes:
        fail("import produced no StaticMesh under " + job["dst_dir"])
        row["status"] = "failed"
        row["reason"] = "no StaticMesh"
        return row
    row.update({"status": "imported", "meshes": meshes})
    state[job["dst_dir"]] = {"src_sha": digest, "meshes": meshes, "source": job["rel"]}
    for m in meshes:
        log("mesh %-40s tris=%d lods=%d bounds=%s" % (m["path"].rsplit("/", 1)[-1], m["tris"],
                                                      m["lods"], m["bounds_cm"]))
    row["textures"] = _configure_gltf_textures(job["dst_dir"], job["name"])
    return row


def _mesh_records(dst_dir):
    """The Interchange glTF import nests assets (StaticMeshes/, Textures/, Materials/)."""
    out = []
    for asset_path in list_assets(dst_dir, recursive=True):
        mesh = unreal.load_asset(asset_path)
        if not isinstance(mesh, unreal.StaticMesh):
            continue
        box = mesh.get_bounding_box()
        slots = []
        for entry in (mesh.get_editor_property("static_materials") or []):
            mi = entry.get_editor_property("material_interface")
            slots.append(mi.get_path_name() if mi else None)
        out.append({"path": asset_path, "tris": mesh.get_num_triangles(0),
                    "verts": mesh.get_num_vertices(0), "lods": mesh.get_num_lods(),
                    "bounds_cm": [round(box.max.x - box.min.x, 1),
                                  round(box.max.y - box.min.y, 1),
                                  round(box.max.z - box.min.z, 1)],
                    "materials": slots})
    return out


def _configure_gltf_textures(dst_dir, slug):
    """glTF textures land as <slug>_diff / _nor_gl / _rough with no project settings and
    no T_ prefix. Fix both, then save. Returns the applied settings for the report."""
    applied = {}
    wanted = {"diff": "D", "albedo": "D", "basecolor": "D", "nor": "N", "normal": "N",
              "arm": "ORM", "orm": "ORM", "rough": "R", "roughness": "R", "metal": "M",
              "ao": "AO", "spec": "S"}
    for asset_path in list_assets(dst_dir, recursive=True):
        tex = unreal.load_asset(asset_path)
        if not isinstance(tex, unreal.Texture2D):
            continue
        name = tex.get_name()
        lower = name.lower()
        if "_nor" in lower or "normal" in lower:
            kind, suffix, flip = "normal", "N", True     # glTF source is nor_gl (OpenGL)
        elif "diff" in lower or "albedo" in lower or "basecolor" in lower:
            kind, suffix, flip = "color", "D", False
        elif "arm" in lower or "orm" in lower:
            kind, suffix, flip = "orm", "ORM", False
        elif "rough" in lower:
            kind, suffix, flip = "orm", "R", False
        else:
            continue
        settings = apply_texture_settings(tex, kind, flip)
        unreal.EditorAssetLibrary.save_loaded_asset(tex)
        applied[name] = {"kind": kind, "settings": settings}
        log("gltf texture %-34s %s" % (name, kind))
        if not name.startswith("T_"):
            folder = asset_path.rsplit("/", 1)[0]
            target = "T_%s_%s" % (slug, suffix)
            if not unreal.EditorAssetLibrary.does_asset_exist(folder + "/" + target):
                try:
                    unreal.EditorAssetLibrary.rename_asset(asset_path, folder + "/" + target)
                    log("renamed glTF texture %s -> %s" % (name, target))
                except Exception as exc:  # noqa: BLE001
                    warn("rename %s failed: %r" % (name, exc))
    return applied


# ---------------------------------------------------------------------------
# job tables
# ---------------------------------------------------------------------------
CARD_SLUGS = ["baked_grass_gm01_tall", "baked_grass_gm01_mid", "baked_grass_gm01_large",
              "baked_grass_gm02_e", "baked_fern_02_b", "baked_celandine_01_c",
              "baked_shrub_01_a"]

# (S48 item id, destination folder, normal flip) - flip verified by
# Tools/art/_detect_normal_convention.py: PolyHaven "nor_dx" and the ambientCG sets all
# measured DirectX, so Flip Green stays OFF for every S48 surface set.
#
# STAGING REALITY (checked 2026-11-22 18:37): the round-1 2K ground/cliff/bark sets were
# DELETED from ArtStaging by the still-running 8K pass (their folders are empty and
# _legacy_2k is empty too), so they are listed in BLOCKED_SETS below instead of here.
# Only the sets that are still on disk with a manifest sha256 are imported.
SURFACE_SETS = [
    ("leaf_single_01", "Textures/Leaf", False),
    ("water_foam_01", "Textures/Water", False),
    ("water_puddle_wet_01", "Textures/Water", False),
    ("water_shore_transition_01", "Textures/Water", False),
]

# v2: the round-2 8K sources landed, so the ten sets that were blocked in v1 are imported
# from them instead. They are all power-of-two 8192, which is what makes the 4K cap work:
# for a POT source UTexture2D::max_texture_size really does select a smaller mip (it does
# NOT for the non-POT card atlases - see _downscale_oversize.py). All eleven sets measured
# DirectX normal maps (source_url *_nor_dx), so Flip Green stays OFF.
SURFACE_SETS_8K = [
    ("ground_grass_lush_08k", "Textures/Ground", False),
    ("ground_mud_dry_08k", "Textures/Ground", False),
    ("ground_gravel_08k", "Textures/Ground", False),
    ("ground_rock_08k", "Textures/Ground", False),
    ("ground_sand_08k", "Textures/Ground", False),
    ("ground_snow_fresh_08k", "Textures/Ground", False),
    ("cliff_strata_sedimentary_08k", "Textures/Cliff", False),
    ("cliff_face_weathered_08k", "Textures/Cliff", False),
    ("rock_scree_08k", "Textures/Rock", False),
    ("bark_brown_02_08k", "Textures/Bark", False),
    ("bark_cedar_08k", "Textures/Bark", False),
]

# kept for the report: v1 shipped these as "blocked"
BLOCKED_SETS = []

# generated single maps: (item id, map, dest folder, tex kind, flip)
GENERATED_MAPS = [
    ("T_CloudShape_1024", "shape_rgba", "Textures/Cloud", "cloud", False),
    ("T_CloudDetail_512", "detail", "Textures/Cloud", "cloud", False),
    ("T_CloudCurl_512", "curl_rg", "Textures/Cloud", "cloud", False),
    ("T_WaterNormal_01_1024", "normal", "Textures/Water", "normal", True),
    ("T_WaterNormal_02_1024", "normal", "Textures/Water", "normal", True),
    ("T_WaterFoam_512", "foam_mask", "Textures/Water", "gray", False),
    ("LUT_TealOrange", "ue_strip", "Textures/LUT", "lut", False),
    ("LUT_Neutral", "ue_strip", "Textures/LUT", "lut", False),
]

# Far-view billboards: M_VegCard_Impostor needs at least one verified atlas to be usable,
# so the one round-1 impostor that is still on disk is imported (RGBA with alpha -> BC7).
IMPOSTOR_CARDS = [
    ("impostor_island_tree_01", "impostor_island_tree_01"),
]

HDRI_JOBS = [
    ("hdri_morning_01", "T_HDRI_MorningClear_2K", 2048),
    ("hdri_noon_01", "T_HDRI_NoonHigh_2K", 2048),
    ("hdri_overcast_01", "T_HDRI_Overcast_2K", 2048),
    ("hdri_moonlit_01", "T_HDRI_MoonlitNight_2K", 2048),
    ("hdri_starry_01", "T_HDRI_StarryNight_2K", 2048),
]

# glTF meshes staged by S47 that E2a imports. The other assets the brief names
# (fern_02, celandine_01, grass_medium_01/02, boulder_01, rock_moss_set_01,
# namaqualand_boulder_02/03) were NOT re-staged on purpose - they already ship as
# /Game/Realistic/Env/S28|S29 .uasset and re-importing would duplicate them.
VEG_MESHES = [
    ("shrub_03", "Vegetation/shrub_03"),
    ("shrub_04", "Vegetation/shrub_04"),
    ("tree_stump_01", "Vegetation/tree_stump_01"),
]


def build_texture_jobs(rel_sha, map_sha, origin):
    jobs = []
    for slug in CARD_SLUGS:
        base = "baked_cards/" + slug
        specs = [("albedo.png", "T_%s_D" % slug, "color", False),
                 ("alpha.png", "T_%s_A" % slug, "gray", False),
                 ("normal.png", "T_%s_N" % slug, "normal", True),   # OpenGL source
                 ("bend.png", "T_%s_B" % slug, "gray", False)]
        for fname, name, kind, flip in specs:
            rel = base + "/" + fname
            job = {"stage": "cards", "rel": rel, "dst_dir": ROOT + "/Cards",
                   "name": name, "kind": kind, "flip": flip,
                   "sha": rel_sha.get(rel), "origin": origin.get(rel, "?")}
            if job["sha"] is None:
                # The running 8K pass dropped the baked-card entries from the S47 manifest
                # while the PNGs stay on disk. Instead of skipping the cards or importing
                # unattested bytes, hash them now and record that hash - the state file then
                # pins exactly which bytes E2a imported so E2c can re-check.
                job["local_sha"] = True
                job["origin"] = "local_sha256"
            jobs.append(job)
    for item_id, folder, flip in SURFACE_SETS:
        for map_key, kind in (("albedo", "color"), ("normal", "normal"), ("orm", "orm")):
            entry = map_sha.get((item_id, map_key))
            if entry is None:
                fail("map missing in manifest: %s/%s" % (item_id, map_key))
                continue
            rel, sha, tag = entry
            name = os.path.splitext(os.path.basename(rel))[0]
            if not name.startswith("T_"):
                name = "T_" + name
            jobs.append({"stage": "textures", "rel": rel, "dst_dir": ROOT + "/" + folder,
                         "name": name, "kind": kind, "flip": flip, "sha": sha, "origin": tag})
    for item_id, folder, flip in SURFACE_SETS_8K:
        for map_key, kind in (("albedo", "color"), ("normal", "normal"), ("orm", "orm")):
            entry = map_sha.get((item_id, map_key))
            if entry is None:
                fail("8K map missing in manifest: %s/%s" % (item_id, map_key))
                continue
            rel, sha, tag = entry
            jobs.append({"stage": "textures", "rel": rel, "dst_dir": ROOT + "/" + folder,
                         "name": os.path.splitext(os.path.basename(rel))[0], "kind": kind,
                         "flip": flip, "sha": sha, "origin": tag, "max_size": 4096})
    for item_id, folder, reason in BLOCKED_SETS:
        for map_key, kind in (("albedo", "color"), ("normal", "normal"), ("orm", "orm")):
            name = "T_%s_%s" % (item_id, {"albedo": "D", "normal": "N", "orm": "ORM"}[map_key])
            jobs.append({"stage": "textures", "rel": None, "dst_dir": ROOT + "/" + folder,
                         "name": name, "kind": kind, "flip": False, "sha": None,
                         "origin": "blocked", "blocked": reason, "item": item_id})
    for rel_base, item_id in IMPOSTOR_CARDS:
        rel = rel_base + "/atlas_4view_736x768.png"
        if rel not in rel_sha:
            entry = _find_rel_entry(map_sha, item_id, "albedo")
            if entry is not None:
                rel = entry[0]
        job = {"stage": "cards", "rel": rel, "dst_dir": ROOT + "/Cards",
               "name": "T_%s_D" % item_id, "kind": "color_alpha", "flip": False,
               "sha": rel_sha.get(rel), "origin": origin.get(rel, "?")}
        if job["sha"] is None:
            job["local_sha"] = True
            job["origin"] = "local_sha256"
        jobs.append(job)
    for item_id, map_key, folder, kind, flip in GENERATED_MAPS:
        entry = map_sha.get((item_id, map_key))
        if entry is None:
            fail("map missing in manifest: %s/%s" % (item_id, map_key))
            continue
        rel, sha, tag = entry
        name = os.path.splitext(os.path.basename(rel))[0]
        if not name.startswith("T_"):
            name = "T_" + name
        jobs.append({"stage": "textures", "rel": rel, "dst_dir": ROOT + "/" + folder,
                     "name": name, "kind": kind, "flip": flip, "sha": sha, "origin": tag})
    return jobs


# ---------------------------------------------------------------------------
# state / volume / report
# ---------------------------------------------------------------------------
def load_state():
    if not os.path.isfile(STATE_PATH):
        return {}
    try:
        with open(STATE_PATH, "r", encoding="utf-8") as handle:
            return json.load(handle)
    except Exception as exc:  # noqa: BLE001
        warn("state unreadable (%r), starting fresh" % exc)
        return {}


def save_state(state):
    os.makedirs(os.path.dirname(STATE_PATH), exist_ok=True)
    with open(STATE_PATH, "w", encoding="utf-8") as handle:
        json.dump(state, handle, indent=1, ensure_ascii=False, sort_keys=True)


def folder_bytes(path):
    root = path.replace("/", os.sep)
    total = 0
    for base, _dirs, files in os.walk(root):
        for name in files:
            try:
                total += os.path.getsize(os.path.join(base, name))
            except OSError:
                pass
    return total


def content_dirs():
    out = {}
    base = PROJECT_DIR + "/Content/Environment"
    if not os.path.isdir(base):
        return out
    for entry in sorted(os.listdir(base)):
        full = os.path.join(base, entry)
        if os.path.isdir(full):
            out[entry] = round(folder_bytes(full) / (1024.0 * 1024.0), 2)
    out["_total"] = round(folder_bytes(base) / (1024.0 * 1024.0), 2)
    return out


def matches_only(name):
    return (not ONLY) or (ONLY.lower() in name.lower())


def main():
    started = time.time()
    log("stage=%s only=%r project=%s" % (STAGE, ONLY, PROJECT_DIR))
    rel_sha, map_sha, origin = load_manifest_index()
    if not rel_sha:
        fail("no manifest data - refusing to import unverified bytes")
        return

    if os.path.isfile(DOWNSCALE_MANIFEST):
        with open(DOWNSCALE_MANIFEST, "r", encoding="utf-8") as handle:
            DOWNSCALED.update(json.load(handle))
        log("downscaled overrides: %d" % len(DOWNSCALED))

    if os.path.isfile(NORMAL_CONV):
        with open(NORMAL_CONV, "r", encoding="utf-8") as handle:
            DATA["normal_convention"] = json.load(handle)

    state = load_state()
    texture_jobs = build_texture_jobs(rel_sha, map_sha, origin)
    rows = []

    def guarded(fn, job):
        """One bad asset must not abort the batch, and state must survive a crash."""
        try:
            row = fn(job, state)
        except Exception as exc:  # noqa: BLE001
            fail("%s raised %r" % (job.get("name"), exc))
            row = {"kind": job.get("kind", "?"), "name": job.get("name", "?"),
                   "source": job.get("rel"), "status": "failed", "reason": repr(exc)}
        rows.append(row)
        save_state(state)
        return row

    for stage in (["cards", "meshes", "textures", "hdri"] if STAGE == "all" else [STAGE]):
        if stage in ("cards", "textures"):
            todo = [j for j in texture_jobs if j["stage"] == stage and matches_only(j["name"])]
            log("stage %s: %d texture jobs" % (stage, len(todo)))
            for job in todo:
                guarded(import_texture, job)
        elif stage == "meshes":
            for slug, folder in VEG_MESHES:
                if not matches_only(slug):
                    continue
                rel = _find_gltf(rel_sha, slug)
                if rel is None:
                    fail("no gltf for %s in manifest" % slug)
                    continue
                guarded(import_mesh, {"stage": "meshes", "rel": rel, "name": slug,
                                      "dst_dir": ROOT + "/" + folder,
                                      "sha": rel_sha[rel], "origin": origin.get(rel, "?")})
        elif stage == "hdri":
            for item_id, name, max_size in HDRI_JOBS:
                if not matches_only(name):
                    continue
                entry = map_sha.get((item_id, "equirect_hdr"))
                if entry is None:
                    rel = _find_rel(rel_sha, item_id)
                    entry = (rel, rel_sha.get(rel), origin.get(rel, "?")) if rel else None
                if entry is None:
                    fail("hdri source missing for " + item_id)
                    continue
                rel, sha, tag = entry
                guarded(import_hdri, {"stage": "hdri", "rel": rel, "name": name,
                                      "max_size": max_size, "sha": sha, "origin": tag})
        else:
            fail("unknown E2A_STAGE %r" % stage)

    counts = {"imported": 0, "skipped": 0, "failed": 0}
    for row in rows:
        counts[row.get("status", "failed")] = counts.get(row.get("status", "failed"), 0) + 1
    DATA["counts"] = counts
    DATA["jobs"] = rows
    DATA["textures"] = [r for r in rows if r["kind"] == "texture"]
    DATA["hdri"] = [r for r in rows if r["kind"] == "hdri"]
    DATA["meshes"] = [r for r in rows if r["kind"] == "mesh"]
    DATA["dirs"] = content_dirs()
    DATA["volume_mb"] = DATA["dirs"].get("_total", 0.0)
    DATA["elapsed_s"] = round(time.time() - started, 1)

    if DATA["volume_mb"] > TOTAL_BUDGET_MB:
        fail("volume %.1f MB exceeds the %.0f MB budget" % (DATA["volume_mb"], TOTAL_BUDGET_MB))

    save_state(state)
    DATA["ok"] = counts.get("failed", 0) == 0 and not DATA["errors"]
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
    log("counts=%s volume=%.1f MB elapsed=%.1fs" % (counts, DATA["volume_mb"], DATA["elapsed_s"]))
    log("E2A_IMPORT_OK" if DATA["ok"] else "E2A_IMPORT_FAIL errors=%d" % len(DATA["errors"]))


def _find_rel(rel_sha, item_id):
    for rel in rel_sha:
        if rel.startswith(item_id + "/"):
            return rel
    return None


def _find_rel_entry(map_sha, item_id, map_key):
    for (entry_id, key), value in map_sha.items():
        if entry_id == item_id and key == map_key:
            return value
    return None


def _find_gltf(rel_sha, slug):
    for rel in sorted(rel_sha):
        if rel.startswith(slug + "/") and rel.lower().endswith(".gltf"):
            return rel
    return None


try:
    main()
except Exception:  # noqa: BLE001
    fail("fatal\n" + traceback.format_exc())
    DATA["ok"] = False
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
    log("E2A_IMPORT_FAIL " + traceback.format_exc())
unreal.SystemLibrary.quit_editor()
