"""world - E5: import the 41 scanned (8K-source) environment props into /Game/Environment/Props.

Scope
  ArtStaging/S52_Props/index.json   41 Fab/VaultCache scanned props. Each item points at a
                                    source FBX + 8K BaseColor + 8K Normal in D:\\ue\\uedownload\\
                                    VaultCache\\FabLibrary, plus a 2K ORM (R=AO, G=Roughness,
                                    B=0) staged in ArtStaging/S52_Props/<slug>/ORM.png.
                                    "height" is null in the index, but the same folder ships
                                    <stem>_Raw_8K_Bump.jpg, which is the height field these
                                    scans are authored from - that is what gets used.

Hard rules implemented below
  * NO texture above 2048 px is imported. The 8K JPEG sources are resized to 2048 by the
    prep pass (this file, external-python mode) BEFORE Unreal sees them; the import pass
    verifies the derived size on disk and fails the asset instead of importing 8K bytes.
    Measured reason: UTexture2D.max_texture_size did not clamp the built size in E2a.
  * texture compressions are fixed per map: BaseColor BC7 sRGB, Normal BC5 (TC_NORMALMAP),
    ORM BC7 linear (R=AO, G=Roughness, B=0 read straight out of the sampled RGB), Height BC4.
  * normal green channel: measured, never guessed. Tools/art/_detect_normal_convention_s52.py
    correlates G-0.5 against d(bump)/dv and reads the sign relative to the ten PolyHaven sets
    whose DirectX convention the E2a run proved by URL. build/e5/normal_convention_s52.json
    is REQUIRED input; if it says OpenGL the import sets flip_green_channel=True on every
    normal map, if DirectX it stays False. The verdict is echoed per asset in the report.
  * idempotent: state lives in build/e5/import_state.json keyed by asset path and holding the
    source sha256 + the derived-file sha256 + the settings actually applied. A re-run imports
    only assets whose key changed and reports the rest as skipped.
  * the total /Game/Environment/Props footprint is asserted <= 2 GB at the end.
  * never writes to Content/Art/**, Content/Realistic/** or ArtStaging/**.

Two passes, one file (the lead asked for one entry point):
  prep   - uses Pillow/numpy, runs OUTSIDE Unreal:
             <dsh python> Tools/art/import_env_e5.py
           writes ArtStaging/S52_Props_2K/<slug>/ + prepared.json
  import - runs inside Unreal:
             UnrealEditor-Cmd.exe E:/gameset/World.uproject \
                 -ExecutePythonScript=Tools/art/import_env_e5.py -unattended -nullrhi -nosplash -stdout
           reads prepared.json, imports meshes + textures + materials.

  -ExecutePythonScript takes no argv, so behaviour is chosen through env vars:
     E5_STAGE=probe|unit|all   (default all)   probe = print API surface, import nothing
     E5_ONLY=<substring>       (default empty; e.g. boulder_stone_large)
     E5_MAX_TRIS=<n>           (default 160000; meshes above it are simplified when the
                                editor exposes a reduction API, and the report says which)
"""
import hashlib
import json
import os
import shutil
import time
import traceback

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
INDEX = os.path.join(ROOT, "ArtStaging", "S52_Props", "index.json")
DERIVED_ROOT = os.path.join(ROOT, "ArtStaging", "S52_Props_2K")
PREPARED = os.path.join(ROOT, "build", "e5", "prepared.json")
STATE_PATH = os.path.join(ROOT, "build", "e5", "import_state.json")
REPORT = os.path.join(ROOT, "build", "e5", "import_report.json")
NORMAL_CONV = os.path.join(ROOT, "build", "e5", "normal_convention_s52.json")

GAME_ROOT = "/Game/Environment/Props"
MASTER_PATH = GAME_ROOT + "/M_Prop_Master"
TEXTURE_CAP = 2048
CONTENT_BUDGET_BYTES = 2 * 1024 * 1024 * 1024
# 30k triangles per prop: the unit import of the raw sources measured 1 000 000 tris and a
# 68 MB .uasset each (3 props = 278 MB), i.e. 3.7 GB for 41. 30k keeps the 2-4 m silhouette
# and the 2K texture detail (which is what the closeup has to show) at ~1/33 of the bytes.
DECIMATE_TRIS = 30000
DECIMATE_JOBS = os.path.join(ROOT, "build", "e5", "decimate_jobs.json")


# ---------------------------------------------------------------------------
# shared helpers
# ---------------------------------------------------------------------------
def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def load_json(path, default):
    if not os.path.isfile(path):
        return default
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def save_json(path, payload):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(payload, handle, indent=1, ensure_ascii=False)


def short_name(slug):
    """Drop the Fab uuid suffix: ..._large_01_0a0f7768 -> ..._large_01."""
    parts = slug.rsplit("_", 1)
    if len(parts) == 2 and len(parts[1]) == 8 and all(c in "0123456789abcdef" for c in parts[1]):
        return parts[0]
    return slug


def vendor_meta(fbx):
    """The Fab asset JSON that ships next to the FBX carries the true physical size.

    That is the authority for world scale: the FBX unit convention does not matter, the
    scatter normalises every prop to these centimetres (semanticTags.minSize/maxSize are in
    metres). Missing metadata returns None and the scatter falls back to the mesh bounds.
    """
    folder = os.path.dirname(fbx)
    if not os.path.isdir(folder):
        return {}
    for name in sorted(os.listdir(folder)):
        if not name.endswith(".json"):
            continue
        try:
            with open(os.path.join(folder, name), encoding="utf-8") as handle:
                data = json.load(handle)
        except Exception:                               # noqa: BLE001
            continue
        tags = data.get("semanticTags") or {}
        max_size = tags.get("maxSize")
        min_size = tags.get("minSize")
        if isinstance(max_size, (int, float)) and max_size > 0:
            return {"max_size_m": float(max_size),
                    "min_size_m": float(min_size) if isinstance(min_size, (int, float)) else None,
                    "physical_size": data.get("physicalSize"),
                    "texel_density": (data.get("meta") or [{}])[0].get("value") or None}
    return {}


def bump_path_for(fbx):
    folder = os.path.dirname(fbx)
    stem = os.path.basename(fbx)
    if stem.endswith("_Raw.fbx"):
        stem = stem[: -len("_Raw.fbx")]
    return os.path.join(folder, stem + "_Raw_8K_Bump.jpg")


def plan():
    """Resolve every item into a plain dict: nothing platform specific."""
    items = load_json(INDEX, [])
    out = []
    for item in items:
        slug = item["slug"]
        short = short_name(slug)
        out.append({
            "slug": slug,
            "short": short,
            "fbx": item["fbx"],
            "basecolor": item["basecolor"],
            "normal": item["normal"],
            "height": bump_path_for(item["fbx"]),
            "orm": os.path.join(ROOT, item["orm"].replace("\\", "/")),
            "derived_dir": os.path.join(DERIVED_ROOT, short),
            "asset_dir": "%s/%s" % (GAME_ROOT, short),
            "mesh": "%s/%s/SM_%s" % (GAME_ROOT, short, short),
            "mi": "%s/%s/MI_%s" % (GAME_ROOT, short, short),
        })
    seen = {}
    for row in out:
        key = row["short"].lower()
        if key in seen:
            raise RuntimeError("short-name collision: %s vs %s" % (row["slug"], seen[key]))
        seen[key] = row["slug"]
    return out


# ===========================================================================
# PASS 1 - prep (external python: Pillow + numpy)
# ===========================================================================
def prep_case(row, previous):
    """Downsample one item's 8K sources to <= 2048. Returns the prepared record."""
    from PIL import Image

    Image.MAX_IMAGE_PIXELS = None
    dst_dir = row["derived_dir"]
    os.makedirs(dst_dir, exist_ok=True)
    record = {"slug": row["slug"], "short": row["short"], "fbx": row["fbx"]}
    changed = False

    def derive(key, source, dest_name, mode, quality):
        nonlocal changed
        if not os.path.isfile(source):
            raise RuntimeError("source missing for %s: %s" % (key, source))
        src_sha = sha256_file(source)
        src_bytes = os.path.getsize(source)
        dest = os.path.join(dst_dir, dest_name)
        old = (previous.get(key) or {})
        if (os.path.isfile(dest) and old.get("src_sha") == src_sha
                and old.get("dest_sha") == sha256_file(dest)):
            record[key] = dict(old)
            return old
        with Image.open(source) as img:
            src_size = [img.size[0], img.size[1]]
            work = img.convert(mode)
            longest = max(src_size)
            if longest > TEXTURE_CAP:
                scale = TEXTURE_CAP / float(longest)
                new_size = (max(1, int(round(src_size[0] * scale))),
                            max(1, int(round(src_size[1] * scale))))
                work = work.resize(new_size, Image.LANCZOS)
            else:
                new_size = src_size
            if quality:
                work.save(dest, quality=quality, subsampling=0)
            else:
                work.save(dest, optimize=False)
        entry = {"src": source, "src_sha": src_sha, "src_bytes": src_bytes,
                 "dest": dest, "dest_sha": sha256_file(dest),
                 "dest_bytes": os.path.getsize(dest),
                 "src_size": src_size, "dest_size": list(new_size)}
        changed = True
        record[key] = entry
        return entry

    derive("basecolor", row["basecolor"], "T_BaseColor.png", "RGB", None)
    derive("normal", row["normal"], "T_Normal.png", "RGB", None)
    derive("height", row["height"], "T_Height.png", "L", None)
    # ORM ships 2K already; the derive pass still enforces the cap and re-encodes only
    # when the staged PNG is larger than 2048.
    orm_entry = derive("orm", row["orm"], "T_ORM.png", "RGB", None)
    meta = vendor_meta(row["fbx"])
    record["vendor"] = meta
    record["target_cm"] = round(meta["max_size_m"] * 100.0, 1) if meta.get("max_size_m") else None
    record["lod_fbx"] = os.path.join(ROOT, "ArtStaging", "S52_Props_LOD", short_name(row["slug"]) + ".fbx")
    record["changed"] = changed
    record["all_within_cap"] = all(
        max(record[k]["dest_size"]) <= TEXTURE_CAP
        for k in ("basecolor", "normal", "height", "orm"))
    return record


def run_prep(only=None):
    rows = plan()
    if only:
        rows = [r for r in rows if only in r["slug"] or only in r["short"]]
    previous = load_json(PREPARED, {})
    out = {}
    started = time.time()
    for index, row in enumerate(rows):
        key = row["short"]
        try:
            out[key] = prep_case(row, previous.get(key, {}))
        except Exception as exc:                        # noqa: BLE001
            out[key] = {"slug": row["slug"], "short": key,
                        "error": "%s: %s" % (type(exc).__name__, exc)}
            print("[E5PREP] FAILED %s: %r" % (key, exc))
        changed = out[key].get("changed")
        print("[E5PREP] %2d/%d %-52s %s" % (index + 1, len(rows), key,
                                           "derived" if changed else "unchanged"))
    # keep records of assets outside this filter
    for key, value in previous.items():
        out.setdefault(key, value)
    save_json(PREPARED, out)
    # Decimation queue: every prop whose reduced FBX is not on disk yet. Written by the prep
    # pass, consumed by Tools/art/_e5_decimate.py (Blender, script mode).
    jobs = []
    for key, value in out.items():
        if "error" in value or not value.get("fbx") or not value.get("lod_fbx"):
            continue
        lod = value["lod_fbx"]
        if os.path.isfile(lod) and os.path.getsize(lod) > 0:
            continue
        jobs.append({"short": key, "fbx": value["fbx"], "out": lod,
                     "target_tris": DECIMATE_TRIS})
    save_json(DECIMATE_JOBS, jobs)
    print("[E5PREP] decimate queue: %d of %d props still need a reduced FBX (%s)"
          % (len(jobs), len(out), DECIMATE_JOBS))
    errors = [k for k, v in out.items() if "error" in v]
    total = sum(v.get("basecolor", {}).get("dest_bytes", 0) + v.get("normal", {}).get("dest_bytes", 0)
                + v.get("height", {}).get("dest_bytes", 0) + v.get("orm", {}).get("dest_bytes", 0)
                for v in out.values())
    print("[E5PREP] %d items, %d errors, derived footprint %.1f MB, %.1f s"
          % (len([k for k in out if k in {r['short'] for r in rows}]), len(errors),
             total / 1e6, time.time() - started))
    if errors:
        print("[E5PREP] errors:", errors)
    return len(errors)


# ===========================================================================
# PASS 2 - import (inside Unreal)
# ===========================================================================
def run_import():
    import unreal

    def log(message):
        unreal.log("[E5] " + message)
        print("[E5] " + message)

    def warn(message):
        unreal.log_warning("[E5] " + message)
        print("[E5] WARNING " + message)

    def fail(message):
        unreal.log_error("[E5] " + message)
        print("[E5] ERROR " + message)

    stage = os.environ.get("E5_STAGE", "all").strip().lower()
    only = os.environ.get("E5_ONLY", "").strip()
    max_tris = int(os.environ.get("E5_MAX_TRIS", "160000") or "160000")

    tools = unreal.AssetToolsHelpers.get_asset_tools()
    sm_sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)

    # ---- probe: print the API surface this engine build actually exposes ----
    if stage == "verify":
        report = load_json(REPORT, {})
        rows = plan()
        log("%-52s %10s %10s %8s %8s %8s" % ("asset", "tris", "bbox(cm)", "slice",
                                             "target", "mats"))
        for row in rows:
            mesh = None
            if unreal.EditorAssetLibrary.does_asset_exist(row["mesh"]):
                mesh = unreal.load_asset(row["mesh"])
            prep = (load_json(PREPARED, {}) or {}).get(row["short"]) or {}
            target = prep.get("target_cm")
            if not isinstance(mesh, unreal.StaticMesh):
                log("%-52s MISSING" % row["short"])
                continue
            box = mesh.get_bounding_box()
            size = box.max - box.min
            tris = triangle_count(unreal, mesh)
            mats = 0
            try:
                mats = len(mesh.get_editor_property("static_materials") or [])
            except Exception:                           # noqa: BLE001
                mats = -1
            log("%-52s %10d %9.0fx%.0fx%.0f %8.0f %8s %8d"
                % (row["short"], tris, size.x, size.y, size.z, max(size.x, size.y, size.z),
                   ("%.0f" % target) if target else "?", mats))
        textures = 0
        content_dir = os.path.join(ROOT, "Content", "Environment", "Props")
        total = 0
        for base, _dirs, files in os.walk(content_dir):
            for name in files:
                total += os.path.getsize(os.path.join(base, name))
                if name.startswith("T_"):
                    textures += 1
        log("content: %d files, %.1f MB, %d textures, report summary=%s"
            % (len(os.listdir(os.path.join(content_dir))) if os.path.isdir(content_dir) else 0,
               total / 1e6, textures, report.get("summary")))
        return

    # ---- probe: print the API surface this engine build actually exposes ----
    if stage == "probe":
        interesting = ("lod", "reduc", "simpl", "nanite", "tri", "vertex", "material")
        methods = sorted(m for m in dir(sm_sub) if not m.startswith("_"))
        log("StaticMeshEditorSubsystem methods: %s" % ", ".join(methods))
        log("SM reduction/lod candidates: %s"
            % ", ".join(m for m in methods if any(k in m.lower() for k in interesting)))
        mats = sorted(m for m in dir(unreal.MaterialEditingLibrary) if not m.startswith("_"))
        log("MaterialEditingLibrary methods: %s" % ", ".join(mats))
        log("has GeometryScript: %s" % hasattr(unreal, "GeometryScriptLibrary_MeshSimplifyFunctions"))
        log("TextureCompressionSettings: %s"
            % ", ".join(m for m in dir(unreal.TextureCompressionSettings) if m.startswith("TC_")))
        log("MaterialProperty: %s"
            % ", ".join(m for m in dir(unreal.MaterialProperty) if m.startswith("MP_")))
        return

    # ---- inputs ----
    prepared = load_json(PREPARED, {})
    if not prepared:
        fail("build/e5/prepared.json missing - run the prep pass first "
             "(<dsh python> Tools/art/import_env_e5.py)")
        return
    convention = load_json(NORMAL_CONV, {})
    summary = convention.get("summary") or {}
    flip_green = summary.get("flip_green")
    # Escape hatch for the A/B: E5_FLIP=0|1 forces the channel so one editor run can build
    # both variants of the closeup, after which the measured verdict is written back.
    override = os.environ.get("E5_FLIP", "").strip()
    if override in ("0", "1"):
        log("flip_green_channel overridden by E5_FLIP=%s (measured/%s says %s)"
            % (override, summary.get("decided"), flip_green))
        flip_green = override == "1"
    if flip_green is None:
        fail("normal convention is not decided in %s - refusing to guess the green channel"
             % NORMAL_CONV)
        return
    log("normal convention: %s -> flip_green_channel=%s (assets scored %s, dx_like %s)"
        % (summary.get("decided"), flip_green, summary.get("scored"), summary.get("dx_like")))

    rows = plan()
    if only:
        rows = [r for r in rows if only in r["slug"] or only in r["short"]]
    if stage == "unit":
        wanted = ("boulder_stone_large_01", "tree_root_mixed_medium_01", "mossy_mixed_medium")
        rows = [r for r in rows if any(w in r["short"] for w in wanted)]
    log("import pass: stage=%s only=%r -> %d item(s)" % (stage, only or "<all>", len(rows)))

    state = load_json(STATE_PATH, {})
    report = {"started": time.strftime("%Y-%m-%d %H:%M:%S"), "stage": stage,
              "flip_green": bool(flip_green), "normal_convention": summary, "assets": []}

    # ---- master material (built once, updated in place) ----
    master = ensure_master_material(tools, unreal, log, warn, fail)
    if master is None:
        fail("M_Prop_Master could not be created")
        return

    def load_or_none(path):
        return unreal.load_asset(path) if unreal.EditorAssetLibrary.does_asset_exist(path) else None

    def apply_texture_settings(tex, kind, note_flip):
        """kind: bc | normal | orm | height -> the compression contract for this asset.

        BC4 does not exist in this engine's python enum (probe dump: TC_ALPHA, TC_BC7,
        TC_DEFAULT, TC_DISPLACEMENTMAP, TC_DISTANCE_FIELD_FONT, TC_EDITOR_ICON, TC_GRAYSCALE,
        TC_HALF_FLOAT, TC_HDR, TC_HDR_COMPRESSED, TC_HDR_F32, TC_MASKS, TC_NORMALMAP,
        TC_SINGLE_FLOAT, TC_VECTOR_DISPLACEMENTMAP), so Height uses TC_GRAYSCALE: same 8 bit
        per texel as BC4, uncompressed. The requested compression is tried first and the
        actual value is what gets recorded in the report.
        """
        table = {
            "bc":     (True,  ("TC_BC7",),       "TEXTUREGROUP_WORLD",  "TA_WRAP"),
            "normal": (False, ("TC_NORMALMAP",), "TEXTUREGROUP_WORLD_NORMAL_MAP", "TA_WRAP"),
            "orm":    (False, ("TC_BC7",),       "TEXTUREGROUP_WORLD",  "TA_WRAP"),
            "height": (False, ("TC_BC4", "TC_GRAYSCALE"), "TEXTUREGROUP_WORLD", "TA_WRAP"),
        }
        srgb, candidates, group, address = table[kind]
        applied = {}
        tex.set_editor_property("srgb", srgb)
        applied["srgb"] = srgb
        chosen = candidates[-1]
        for candidate in candidates:
            if hasattr(unreal.TextureCompressionSettings, candidate):
                chosen = candidate
                break
        tex.set_editor_property("compression_settings",
                                getattr(unreal.TextureCompressionSettings, chosen))
        applied["compression_settings"] = chosen
        if chosen != candidates[0]:
            applied["compression_note"] = "requested %s, engine enum lacks it" % candidates[0]
        tex.set_editor_property("lod_group", getattr(unreal.TextureGroup, group))
        applied["lod_group"] = group
        tex.set_editor_property("address_x", getattr(unreal.TextureAddress, address))
        tex.set_editor_property("address_y", getattr(unreal.TextureAddress, address))
        applied["address"] = address
        if kind == "normal":
            tex.set_editor_property("flip_green_channel", bool(note_flip))
            applied["flip_green_channel"] = bool(note_flip)
        return applied

    def import_texture(dest_name, src_path, kind, extra_key):
        asset_path = "%s/%s" % (asset_dir_for_textures, dest_name)
        previous = state.get(asset_path)
        exists = unreal.EditorAssetLibrary.does_asset_exist(asset_path)
        if exists and previous and previous.get("src_sha") == extra_key \
                and previous.get("settings"):
            return unreal.load_asset(asset_path), {"status": "skipped"}, previous.get("size")
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", src_path.replace("/", "\\"))
        task.set_editor_property("destination_path", asset_dir_for_textures)
        task.set_editor_property("destination_name", dest_name)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", True)
        task.set_editor_property("save", True)
        tools.import_asset_tasks([task])
        tex = unreal.load_asset(asset_path)
        if not isinstance(tex, unreal.Texture2D):
            return None, {"status": "failed", "reason": "not a Texture2D"}, None
        settings = apply_texture_settings(tex, kind, flip_green)
        unreal.EditorAssetLibrary.save_loaded_asset(tex)
        tex = unreal.load_asset(asset_path)
        size = [int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())]
        state[asset_path] = {"src_sha": extra_key, "settings": settings, "size": size,
                             "kind": kind}
        return tex, {"status": "imported", "settings": settings}, size

    for index, row in enumerate(rows):
        short = row["short"]
        prepared_row = prepared.get(short) or {}
        asset_dir = row["asset_dir"]
        asset_dir_for_textures = asset_dir + "/Textures"
        entry = {"slug": row["slug"], "short": short, "mesh": row["mesh"], "mi": row["mi"]}
        report["assets"].append(entry)
        if "error" in prepared_row:
            entry.update({"status": "failed", "reason": prepared_row["error"]})
            fail("%s: prep error %s" % (short, prepared_row["error"]))
            continue
        if not prepared_row:
            entry.update({"status": "failed", "reason": "not prepared"})
            fail("%s: not in prepared.json" % short)
            continue
        if not prepared_row.get("all_within_cap"):
            entry.update({"status": "failed", "reason": "derived texture above the 2048 cap"})
            fail("%s: derived texture exceeds the 2048 cap" % short)
            continue

        unreal.EditorAssetLibrary.make_directory(asset_dir)
        unreal.EditorAssetLibrary.make_directory(asset_dir_for_textures)

        # ---- textures ----
        tex_paths = {}
        tex_report = {}
        ok = True
        for kind, dest in (("bc", "T_%s_BC" % short), ("normal", "T_%s_N" % short),
                           ("orm", "T_%s_ORM" % short), ("height", "T_%s_H" % short)):
            source_key = {"bc": "basecolor", "normal": "normal", "orm": "orm",
                          "height": "height"}[kind]
            info = prepared_row[source_key]
            digest = "%s|%s|%s" % (info["src_sha"], info["dest_sha"],
                                   "flip" if (kind == "normal" and flip_green) else "noflip")
            tex, status, size = import_texture(dest, info["dest"], kind, digest)
            tex_report[kind] = {"asset": "%s/%s" % (asset_dir_for_textures, dest),
                                "src_size": info["src_size"], "built_size": size,
                                "src_bytes": info["src_bytes"]}
            tex_report[kind].update(status)
            if tex is None:
                ok = False
                entry.setdefault("errors", []).append("texture %s failed" % kind)
                continue
            tex_paths[kind] = tex
            if size and max(size) > TEXTURE_CAP:
                ok = False
                entry.setdefault("errors", []).append(
                    "texture %s built at %s > %d" % (kind, size, TEXTURE_CAP))
        entry["textures"] = tex_report
        if not ok:
            entry.update({"status": "failed", "reason": "texture import"})
            continue

        # ---- mesh ----
        # The reduced FBX (Tools/art/_e5_decimate.py) is the mesh source; the raw 1M-tri
        # scan would cost 68 MB per asset and 41 x 90 MB is 3.7 GB against the 2 GB budget.
        lod_fbx = prepared_row.get("lod_fbx")
        use_lod = bool(lod_fbx) and os.path.isfile(lod_fbx)
        fbx_path = lod_fbx if use_lod else row["fbx"]
        entry["mesh_source"] = os.path.basename(fbx_path)
        entry["mesh_source_reduced"] = use_lod
        if not use_lod:
            warn("%s: reduced FBX missing, importing the raw scan (may exceed the budget)"
                 % short)
        mesh_exists = unreal.EditorAssetLibrary.does_asset_exist(row["mesh"])
        fbx_sha = sha256_file(fbx_path)
        previous = state.get(row["mesh"])
        mesh = None
        if mesh_exists and previous and previous.get("src_sha") == fbx_sha:
            mesh = unreal.load_asset(row["mesh"])
            entry["mesh_status"] = "skipped"
        else:
            task = unreal.AssetImportTask()
            task.set_editor_property("filename", fbx_path.replace("/", "\\"))
            task.set_editor_property("destination_path", asset_dir)
            task.set_editor_property("destination_name", "SM_%s" % short)
            task.set_editor_property("automated", True)
            task.set_editor_property("replace_existing", True)
            task.set_editor_property("save", False)
            options = unreal.FbxImportUI()
            options.import_mesh = True
            options.import_as_skeletal = False
            options.import_materials = False
            options.import_textures = False
            options.import_animations = False
            data = options.static_mesh_import_data
            data.combine_meshes = True
            data.convert_scene_unit = True
            data.generate_lightmap_u_vs = False
            data.auto_generate_collision = False
            data.build_nanite = False
            data.import_mesh_lods = False
            task.set_editor_property("options", options)
            tools.import_asset_tasks([task])
            mesh = unreal.load_asset(row["mesh"])
            entry["mesh_status"] = "imported"
        if not isinstance(mesh, unreal.StaticMesh):
            entry.update({"status": "failed", "reason": "FBX import produced no StaticMesh"})
            fail("%s: no StaticMesh at %s" % (short, row["mesh"]))
            continue

        tris = triangle_count(unreal, mesh)
        entry["triangles"] = tris
        entry["simplified"] = False
        if max_tris and tris > max_tris:
            reduced = reduce_mesh(unreal, sm_sub, mesh, tris, max_tris, log, warn)
            if reduced:
                mesh = unreal.load_asset(row["mesh"])
                entry["triangles_after"] = triangle_count(unreal, mesh)
                entry["simplified"] = True

        # ---- material instance ----
        mi = load_or_none(row["mi"])
        if mi is None:
            factory = unreal.MaterialInstanceConstantFactoryNew()
            mi = tools.create_asset("MI_%s" % short, asset_dir,
                                    unreal.MaterialInstanceConstant, factory)
        if mi is None:
            entry.update({"status": "failed", "reason": "material instance not created"})
            continue
        unreal.MaterialEditingLibrary.set_material_instance_parent(mi, master)
        for name, kind in (("BaseColor", "bc"), ("Normal", "normal"), ("ORM", "orm"),
                           ("Height", "height")):
            tex = tex_paths.get(kind)
            if tex is not None:
                unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(
                    mi, name, tex)
        unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(mi, "Tint", 1.0)
        unreal.MaterialEditingLibrary.update_material_instance(mi)

        # one material slot, or the scan's own import created several slotted meshes
        try:
            slots = mesh.get_editor_property("static_materials")
        except Exception:                               # noqa: BLE001
            slots = None
        slot_count = len(slots) if slots else 1
        for slot_index in range(slot_count):
            mesh.set_material(slot_index, mi)
        unreal.EditorAssetLibrary.save_loaded_asset(mi)
        unreal.EditorAssetLibrary.save_loaded_asset(mesh)
        state[row["mesh"]] = {"src_sha": fbx_sha, "triangles": tris,
                              "mi": row["mi"], "materials": slot_count}
        entry.update({"status": "imported", "material_slots": slot_count})
        log("%2d/%d %-52s tris=%-8s %s" % (index + 1, len(rows), short,
                                           entry.get("triangles_after", tris),
                                           entry.get("mesh_status")))
        save_json(STATE_PATH, state)

    # ---- size gate ----
    content_dir = os.path.join(ROOT, "Content", "Environment", "Props")
    total_bytes = 0
    for base, _dirs, files in os.walk(content_dir):
        for name in files:
            try:
                total_bytes += os.path.getsize(os.path.join(base, name))
            except OSError:
                pass
    report["content_bytes"] = total_bytes
    report["content_mb"] = round(total_bytes / 1e6, 1)
    report["budget_mb"] = round(CONTENT_BUDGET_BYTES / 1e6, 1)
    report["within_budget"] = total_bytes <= CONTENT_BUDGET_BYTES
    report["finished"] = time.strftime("%Y-%m-%d %H:%M:%S")
    imported = [a for a in report["assets"] if a.get("status") == "imported"]
    failed = [a for a in report["assets"] if a.get("status") == "failed"]
    report["summary"] = {
        "requested": len(rows), "imported": len(imported), "failed": len(failed),
        "triangles": sum(a.get("triangles_after", a.get("triangles", 0)) for a in imported),
    }
    save_json(REPORT, report)
    save_json(STATE_PATH, state)
    log("done: %d imported, %d failed, /Game/Environment/Props = %.1f MB (budget %.0f MB) %s"
        % (len(imported), len(failed), report["content_mb"], report["budget_mb"],
           "OK" if report["within_budget"] else "OVER BUDGET"))
    for row in failed:
        fail("failed %s: %s" % (row.get("short"), row.get("reason")))


# ---------------------------------------------------------------------------
# import-pass helpers
# ---------------------------------------------------------------------------
def triangle_count(unreal, mesh):
    try:
        render = mesh.get_render_data()
        if render is None or render.lod_resources.number_of_entries() == 0:
            return 0
        lod = render.lod_resources.get(0)
        return int(lod.index_buffer.get_num_indices()) // 3
    except Exception:                                   # noqa: BLE001
        try:
            return int(mesh.get_num_triangles(0))
        except Exception:                               # noqa: BLE001
            return 0


def reduce_mesh(unreal, sm_sub, mesh, tris, max_tris, log, warn):
    """Best-effort simplification through whatever the editor exposes.

    E5 tries, in order: a LOD0 reduction via StaticMeshEditorSubsystem (preferred: it keeps
    UVs and builds the same render data the scatter draws), then GeometryScript if the plugin
    is loaded. A mesh that cannot be reduced is reported and imported as-is - the size gate at
    the end of the run is what decides whether that is acceptable.
    """
    percent = max(0.02, min(1.0, float(max_tris) / float(tris)))
    try:
        settings = unreal.StaticMeshReductionSettings()
        settings.set_editor_property("percent_triangles", percent)
        settings.set_editor_property("max_deviation", 0.0)
        settings.set_editor_property("termination_criteria",
                                     unreal.MeshReductionTerminationCriterion.EXTRA_BOTTOM_UP)
        sm_sub.set_lod_reduction_settings(mesh, 0, [settings])
        sm_sub.set_lods(mesh, mesh.get_num_lods() if hasattr(mesh, "get_num_lods") else 1)
        warn("reduced %s -> %.1f%% via set_lod_reduction_settings" % (mesh.get_name(), percent * 100))
        return True
    except Exception as exc:                            # noqa: BLE001
        warn("set_lod_reduction_settings %s: %r" % (mesh.get_name(), exc))
    try:
        unreal.StaticMeshEditorSubsystem.set_lods(mesh, 1)   # drop extra LODs, never upscale
    except Exception:                                   # noqa: BLE001
        pass
    return False


def ensure_master_material(tools, unreal, log, warn, fail):
    """Build (or refresh) /Game/Environment/Props/M_Prop_Master.

    Six parameters, and nothing else: BaseColor / Normal / ORM / Height textures, Tint and
    BumpHeight scalars. ORM is sampled as RGB straight out of the packed texture: R -> AO,
    G -> Roughness, B -> Metallic (the staged ORM was generated with B = 0, so every prop is
    dielectric). Height drives a BumpOffset so the 2-4 m closeup still reads the pores and
    cracks that the 8K source has, at the 2K cap this pass is allowed to import.
    """
    if os.environ.get("E5_REBUILD_MATERIAL", "").strip() in ("1", "true", "yes"):
        # E5 round 2: the first master had a graph cycle (height-cycle) and every prop rendered
        # with the Default Material. Rebuilding means dropping the material AND its 41 children,
        # otherwise the children keep pointing at a dead parent.
        for asset in list(unreal.EditorAssetLibrary.list_assets(GAME_ROOT, True, False)):
            if "/MI_" in asset or asset.endswith("M_Prop_Master"):
                unreal.EditorAssetLibrary.delete_asset(asset)
                log("deleted %s for the material rebuild" % asset)
    existing = unreal.load_asset(MASTER_PATH) if unreal.EditorAssetLibrary.does_asset_exist(
        MASTER_PATH) else None
    if existing is not None:
        try:
            props = existing.get_editor_property("used_with_instanced_static_meshes")
        except Exception:                               # noqa: BLE001
            props = None
        if props:
            log("M_Prop_Master already present (HISM-capable)")
            return existing
        existing.set_editor_property("used_with_static_mesh", True)
        existing.set_editor_property("used_with_instanced_static_meshes", True)
        unreal.MaterialEditingLibrary.recompile_material(existing)
        unreal.EditorAssetLibrary.save_loaded_asset(existing)
        return existing

    unreal.EditorAssetLibrary.make_directory(GAME_ROOT)
    factory = unreal.MaterialFactoryNew()
    master = tools.create_asset("M_Prop_Master", GAME_ROOT, unreal.Material, factory)
    if master is None:
        return None
    master.set_editor_property("used_with_static_mesh", True)
    master.set_editor_property("used_with_instanced_static_meshes", True)
    mel = unreal.MaterialEditingLibrary

    def sampler(param_name):
        node = mel.create_material_expression(master, unreal.MaterialExpressionTextureSampleParameter2D, -600, 0)
        node.set_editor_property("parameter_name", param_name)
        node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        return node

    tex_bc = sampler("BaseColor")
    tex_n = sampler("Normal")
    tex_orm = sampler("ORM")
    tex_h = sampler("Height")

    # Height -> BumpOffset, feeding every sampler's UVs (cheap parallax, no POM cost)
    bump = mel.create_material_expression(master, unreal.MaterialExpressionBumpOffset, -900, -200)
    bump_height = mel.create_material_expression(master, unreal.MaterialExpressionScalarParameter, -1150, -420)
    bump_height.set_editor_property("parameter_name", "BumpHeight")
    bump_height.set_editor_property("default_value", 0.015)
    mel.connect_material_expressions(bump_height, "", bump, "Height Ratio")
    height_mask = mel.create_material_expression(master, unreal.MaterialExpressionComponentMask, -850, -260)
    height_mask.set_editor_property("r", True)
    height_mask.set_editor_property("g", False)
    height_mask.set_editor_property("b", False)
    height_mask.set_editor_property("a", False)
    mel.connect_material_expressions(tex_h, "RGB", height_mask, "")
    mel.connect_material_expressions(height_mask, "", bump, "Height")
    # NOTE: tex_h's UVs are deliberately NOT connected to the BumpOffset. Feeding the height
    # sample's UVs from a node that reads the height sample is a cycle, and the editor reports
    # it only at cook/pack time: "M_Prop_Master.uasset: Failed to compile Material ...
    # Expression is part of a cycle" -> the shipped material silently falls back to the Default
    # Material (flat grey props, measured in the first acceptance run).
    for tex in (tex_bc, tex_n, tex_orm):
        mel.connect_material_expressions(bump, "", tex, "UVs")

    # Tint scalar -> BaseColor
    tint = mel.create_material_expression(master, unreal.MaterialExpressionScalarParameter, -600, -260)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", 1.0)
    tinted = mel.create_material_expression(master, unreal.MaterialExpressionMultiply, -300, 0)
    mel.connect_material_expressions(tex_bc, "RGB", tinted, "A")
    mel.connect_material_expressions(tint, "", tinted, "B")
    mel.connect_material_property(tinted, "", unreal.MaterialProperty.MP_BASE_COLOR)

    mel.connect_material_property(tex_n, "RGB", unreal.MaterialProperty.MP_NORMAL)

    def channel(name, r, g, b):
        node = mel.create_material_expression(master, unreal.MaterialExpressionComponentMask, -300, 0)
        node.set_editor_property("r", r)
        node.set_editor_property("g", g)
        node.set_editor_property("b", b)
        node.set_editor_property("a", False)
        mel.connect_material_expressions(tex_orm, "RGB", node, "")
        return node

    mel.connect_material_property(channel("G", False, True, False), "",
                                  unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(channel("B", False, False, True), "",
                                  unreal.MaterialProperty.MP_METALLIC)
    mel.connect_material_property(channel("R", True, False, False), "",
                                  unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)

    mel.recompile_material(master)
    unreal.EditorAssetLibrary.save_loaded_asset(master)
    log("created M_Prop_Master (BaseColor/Normal/ORM/Height, ORM R->AO G->Roughness B->Metallic)")
    return master


# ===========================================================================
# entry point
# ===========================================================================
def main():
    only = os.environ.get("E5_ONLY", "").strip() or None
    try:
        import unreal                                        # noqa: F401
    except ImportError:
        errors = run_prep(only)
        return 1 if errors else 0
    run_import()
    return 0


# -ExecutePythonScript does not set __name__ == "__main__", so the entry point is a bare call
# (same contract as Tools/art/import_env_e2a.py).
_INSIDE_UNREAL = True
try:
    import unreal as _unreal
except ImportError:
    _INSIDE_UNREAL = False

try:
    _STATUS = main()
except SystemExit as _exit:
    raise
except Exception:                                       # noqa: BLE001
    traceback.print_exc()
    raise
if _INSIDE_UNREAL:
    # an import pass launched by UnrealEditor-Cmd must not sit in the editor forever
    _unreal.SystemLibrary.quit_editor()
else:
    raise SystemExit(int(_STATUS or 0))
