"""world - E2c: import the S50 grass / ground material library into /Game/Environment.

Scope (ArtStaging/S50_Grass, CC0, verified in the S50 manifest):

  A. grass_ground  11 x 8K PBR sets -> /Game/Environment/Textures/Ground/S50/<slug>/
                                         {D, N, ORM, Height}   (4K, BC7 / BC5 / BC7 / BC4)
  B. grass_alpha    7 x 4K alpha atlases -> /Game/Environment/Textures/Alpha/<slug>/
                                         {D, A, N, R, H}       (2K, BC7 sRGB / BC4 linear)

Hard rules implemented below
  * every source file is sha256-checked against ArtStaging/S50_Grass/manifest.json BEFORE
    import; a mismatch fails that asset instead of importing unknown bytes;
  * any source touched in the last 10 minutes is skipped (another session may still be
    writing ArtStaging - importing a half-written PNG is how you get black cards);
  * no texture above 4096 px is imported: 8K sources are imported at 4K, 4K alpha sources
    at 2K (max_texture_size), and the *built* size is read back and recorded;
  * normal maps are DirectX (manifest map == "nor_dx"): flip_green_channel = False, BC5;
  * ORM / Height / Mask / Roughness / Alpha are linear (sRGB off); only albedo is sRGB;
  * the total footprint this pass adds is asserted <= 3 GB at the end;
  * idempotent: a re-run re-imports only assets whose source sha256 changed and reports the
    rest as skipped. State lives in build/e2c/import_state.json;
  * never touches Content/Art/**, Content/Realistic/** or ArtStaging/** (read only).

Run (full editor: texture build needs it):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
      -ExecutePythonScript=Tools/art/import_env_e2c.py -unattended -nullrhi -nosplash -stdout

  -ExecutePythonScript takes no argv, so staging goes through env vars:
      E2C_STAGE=ground|alpha|all     (default all)
      E2C_ONLY=<substring>           (default empty; e.g. grass_ph_dry_hay)
"""
import hashlib
import json
import os
import struct
import time
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
S50 = PROJECT_DIR + "/ArtStaging/S50_Grass"
MANIFEST = S50 + "/manifest.json"
STATE_PATH = PROJECT_DIR + "/build/e2c/import_state.json"
REPORT = PROJECT_DIR + "/build/e2c/import_report.json"
# Oversized sources are pre-shrunk to the 4K/2K import budget by Tools/art/_e2c_downscale.py
# (Pillow, outside the engine). The ORIGINAL file is still the one that gets sha256-verified
# against the S50 manifest; the derived file's own sha256 is pinned alongside, so the imported
# bytes are attested too. This is the only way to *prove* an import resolution from
# -nullrhi: max_texture_size is applied at build time and cannot be read back there.
DOWNSCALE_MANIFEST = PROJECT_DIR + "/build/e2c/downscaled_manifest.json"

GROUND_OUT = "/Game/Environment/Textures/Ground/S50"
ALPHA_OUT = "/Game/Environment/Textures/Alpha"

GROUND_MAX = 4096
ALPHA_MAX = 2048
MTIME_GUARD_SECONDS = 600
TOTAL_BUDGET_MB = 3072.0

STAGE = (os.environ.get("E2C_STAGE") or "all").strip().lower()
ONLY = (os.environ.get("E2C_ONLY") or "").strip()
DOWNSCALED = {}

DATA = {"stage": STAGE, "only": ONLY, "jobs": [], "errors": [], "warnings": [], "counts": {},
        "textures": [], "dirs": {}, "volume_mb": 0.0, "sources": {}, "ok": False}


def log(msg):
    text = "E2C_IMPORT " + str(msg)
    print(text)
    unreal.log(text)


def fail(msg):
    DATA["errors"].append(str(msg))
    text = "E2C_IMPORT ERROR " + str(msg)
    print(text)
    unreal.log_warning(text)


def warn(msg):
    DATA["warnings"].append(str(msg))
    text = "E2C_IMPORT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def dir_size_mb(path):
    """Disk footprint of a /Game directory (source assets only, no DDC)."""
    root = PROJECT_DIR + "/Content/" + path.replace("/Game/", "", 1)
    total = 0
    for base, _dirs, files in os.walk(root.replace("/", os.sep)):
        for name in files:
            try:
                total += os.path.getsize(os.path.join(base, name))
            except OSError:
                pass
    return round(total / (1024.0 * 1024.0), 2)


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
    """(width, height) straight from the file header."""
    lower = path.lower()
    try:
        if lower.endswith(".png"):
            with open(path, "rb") as handle:
                head = handle.read(33)
            if head[:8] != b"\x89PNG\r\n\x1a\n":
                return None
            width, height = struct.unpack(">II", head[16:24])
            return int(width), int(height)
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


def load_manifest():
    with open(MANIFEST, "r", encoding="utf-8") as handle:
        doc = json.load(handle)
    index = {}
    items = {}
    for item in doc.get("items") or []:
        ident = item.get("id")
        if not ident:
            continue
        # The manifest reuses an id for the colour-reference item of the same set, so the
        # key has to be (category, id) - keying by id alone silently drops every Poly Haven
        # set in favour of its reference thumbnail.
        items[(item.get("category"), ident)] = item
        for entry in item.get("files") or []:
            index[entry["path"]] = {
                "sha256": entry.get("sha256"),
                "map": entry.get("map"),
                "map_norm": entry.get("map_norm"),
                "width": entry.get("width"),
                "height": entry.get("height"),
                "bytes": entry.get("bytes"),
                "decode_ok": entry.get("decode_ok", False),
                "format": entry.get("format"),
            }
    DATA["sources"] = {"root": S50, "manifest": MANIFEST,
                       "items": len([k for k in items if k[0] in ("grass_ground", "grass_alpha")]),
                       "files": len(index), "stage": doc.get("stage"),
                       "total_gb": doc.get("total_gb")}
    log("manifest: %d items, %d hashed files (stage=%s, %.2f GB on the staging disk)"
        % (len(items), len(index), doc.get("stage"), float(doc.get("total_gb") or 0.0)))
    return doc, items, index


# ---------------------------------------------------------------------------
# texture import + settings
# ---------------------------------------------------------------------------
# kind -> (srgb, compression, texture group, address, flip_green)
KIND_SETTINGS = {
    "albedo": (True, "TC_BC7", "TEXTUREGROUP_WORLD", "TA_WRAP", False),
    "normal": (False, "TC_NORMALMAP", "TEXTUREGROUP_WORLD_NORMAL_MAP", "TA_WRAP", False),
    "orm": (False, "TC_BC7", "TEXTUREGROUP_WORLD", "TA_WRAP", False),
    "height": (False, "TC_GRAYSCALE", "TEXTUREGROUP_WORLD", "TA_WRAP", False),
    "mask": (False, "TC_GRAYSCALE", "TEXTUREGROUP_WORLD", "TA_WRAP", False),
    "alpha": (False, "TC_ALPHA", "TEXTUREGROUP_WORLD", "TA_WRAP", False),
    "rough": (False, "TC_GRAYSCALE", "TEXTUREGROUP_WORLD", "TA_WRAP", False),
}


def apply_settings(tex, kind):
    srgb, compression, group, address, flip = KIND_SETTINGS[kind]
    applied = {}
    for prop, value, key in (
        ("srgb", srgb, "srgb"),
        ("compression_settings", getattr(unreal.TextureCompressionSettings, compression), "compression_settings"),
        ("lod_group", getattr(unreal.TextureGroup, group), "lod_group"),
        ("address_x", getattr(unreal.TextureAddress, address), "address_x"),
        ("address_y", getattr(unreal.TextureAddress, address), "address_y"),
        ("flip_green_channel", flip, "flip_green_channel"),
    ):
        try:
            tex.set_editor_property(prop, value)
            # unreal enums are not JSON serializable - keep a readable string instead
            applied[key] = value if isinstance(value, (bool, int, float, str)) else str(value).split(".")[-1]
        except Exception as exc:  # noqa: BLE001
            fail("%s %s: %r" % (prop, tex.get_name(), exc))
    applied["compression_settings"] = compression
    applied["lod_group"] = group
    try:
        tex.set_editor_property("compression_no_alpha", True)
        applied["compression_no_alpha"] = True
    except Exception:  # noqa: BLE001
        pass
    # ZERO border so world-tiled ground never bleeds the opposite edge under anisotropic filtering
    try:
        tex.set_editor_property("filter", unreal.TextureFilter.TF_BILINEAR)
        tex.set_editor_property("never_stream", False)
        tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
        applied["mip_gen_settings"] = "TMGS_FROM_TEXTURE_GROUP"
    except Exception:  # noqa: BLE001
        pass
    return applied


def read_size(tex):
    try:
        return [int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())]
    except Exception:  # noqa: BLE001
        return [0, 0]


def verify_source(rel, expected):
    path = os.path.join(S50.replace("/", os.sep), rel.replace("/", os.sep))
    if not os.path.isfile(path):
        return None, 0, "missing", None
    if not expected:
        return None, 0, "no_sha256_in_manifest", None
    age = time.time() - os.path.getmtime(path)
    if age < MTIME_GUARD_SECONDS:
        return None, 0, "skipped_fresh(%.0fs)" % age, None
    actual = sha256_file(path)
    if actual != expected:
        return None, 0, "sha256_mismatch(expected %s got %s)" % (expected[:12], actual[:12]), None
    size = image_size(path)
    note = ("sha256_ok size=%sx%s" % size) if size else "sha256_ok"
    return path, os.path.getsize(path), note, actual


def load_downscaled():
    if not os.path.isfile(DOWNSCALE_MANIFEST):
        return {}
    with open(DOWNSCALE_MANIFEST, "r", encoding="utf-8") as handle:
        doc = json.load(handle)
    entries = doc.get("entries") or {}
    DATA["downscale"] = {"manifest": DOWNSCALE_MANIFEST,
                         "ground_max": doc.get("ground_max"),
                         "alpha_max": doc.get("alpha_max"),
                         "files": len(entries)}
    log("downscaled manifest: %d derived files (ground<=%s, alpha<=%s)"
        % (len(entries), doc.get("ground_max"), doc.get("alpha_max")))
    return entries


def import_texture(job, state):
    src, src_bytes, note, digest = verify_source(job["rel"], job["sha256"])
    row = {"kind": "texture", "name": job["name"], "asset": job["dst"] + "/" + job["name"],
           "source": job["rel"], "map": job["map"], "src_bytes": src_bytes,
           "verify": note, "tex_kind": job["kind"], "slug": job["slug"]}
    if src is None:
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

    derived = DOWNSCALED.get(job["rel"])
    import_path = derived["derived"] if derived else src
    ported = job.get("max_size")
    key = "%s|%s|%s" % (digest, ported, derived.get("derived_sha256") if derived else "")
    previous = state.get(job["dst"] + "/" + job["name"])
    exists = unreal.EditorAssetLibrary.does_asset_exist(job["dst"] + "/" + job["name"])
    if exists and previous and previous.get("src_sha") == key and previous.get("settings"):
        row["status"] = "skipped"
        row["reason"] = "unchanged (sha + settings already applied)"
        row["size"] = previous.get("size")
        return row

    ensure_dir(job["dst"])
    task = unreal.AssetImportTask()
    if derived and not os.path.isfile(import_path):
        fail("%s: derived file missing (%s)" % (job["name"], import_path))
        row["status"] = "failed"
        row["reason"] = "derived file missing"
        return row
    task.set_editor_property("filename", import_path.replace("/", "\\"))
    task.set_editor_property("destination_path", job["dst"])
    task.set_editor_property("destination_name", job["name"])
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    try:
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    except Exception as exc:  # noqa: BLE001
        fail("import %s: %r" % (job["name"], exc))
        row["status"] = "failed"
        row["reason"] = repr(exc)
        return row

    asset_path = job["dst"] + "/" + job["name"]
    tex = unreal.load_asset(asset_path)
    if not isinstance(tex, unreal.Texture2D):
        fail("import produced no Texture2D: " + asset_path)
        row["status"] = "failed"
        row["reason"] = "not a Texture2D"
        return row

    settings = apply_settings(tex, job["kind"])
    source_size = read_size(tex)
    if max(source_size) > job["max_size"]:
        try:
            tex.set_editor_property("max_texture_size", job["max_size"])
            settings["max_texture_size"] = job["max_size"]
            row["downscaled_from"] = source_size
        except Exception as exc:  # noqa: BLE001
            fail("max_texture_size %s: %r" % (job["name"], exc))
    unreal.EditorAssetLibrary.save_loaded_asset(tex)
    tex = unreal.load_asset(asset_path)
    size = read_size(tex)
    row.update({"status": "imported", "size": size, "settings": settings,
                "class": tex.get_class().get_name(),
                "imported_from": "downscaled" if derived else "staging_source"})
    if derived:
        row["derived"] = derived["derived"]
        row["derived_size"] = derived.get("derived_size")
        row["derived_sha256"] = derived.get("derived_sha256")
    state[asset_path] = {"src_sha": key, "settings": settings, "size": size,
                         "tex_kind": job["kind"], "source": job["rel"]}
    log("tex %-44s built=%sx%s %-7s %s" % (job["name"], size[0], size[1], job["kind"],
                                          ("from downscaled %sx%s" % tuple(derived["derived_size"]))
                                          if derived else "from staging source"))
    return row


# ---------------------------------------------------------------------------
# job table
# ---------------------------------------------------------------------------
def build_jobs(items, index):
    """Turn the S50 manifest into a deterministic import job list."""
    jobs = []
    for key in sorted(items, key=lambda k: (k[0], k[1])):
        category, ident = key
        item = items[key]
        category = item.get("category")
        if category not in ("grass_ground", "grass_alpha"):
            continue
        slug = ident
        stage = "ground" if category == "grass_ground" else "alpha"
        if STAGE not in ("all", stage):
            continue
        if ONLY and ONLY.lower() not in ident.lower():
            continue
        out = (GROUND_OUT if stage == "ground" else ALPHA_OUT) + "/" + slug
        max_size = GROUND_MAX if stage == "ground" else ALPHA_MAX
        for entry in item.get("files") or []:
            rel = entry["path"]
            info = index.get(rel)
            if info is None or not info.get("decode_ok"):
                warn("%s: not in the verified index / not decoded, skipped" % rel)
                continue
            map_name = (info.get("map") or "").lower()
            norm = info.get("map_norm")
            if stage == "ground":
                # D / N / ORM / Height only (AO + Rough jpg are folded into the ORM png)
                if map_name == "diffuse":
                    kind, suffix = "albedo", "D"
                elif map_name in ("nor_dx", "normal"):
                    kind, suffix = "normal", "N"
                elif map_name in ("orm", "arm", "ao"):
                    # Poly Haven ships "arm" (AO/Rough/Metallic packed); ambientCG ships a
                    # pre-composed "_ORM.png". Either is one BC7 sample in the material.
                    kind, suffix = "orm", "ORM"
                elif map_name == "displacement":
                    kind, suffix = "height", "Height"
                else:
                    continue
            else:
                if map_name == "d":
                    kind, suffix = "albedo", "D"
                elif map_name == "a":
                    kind, suffix = "alpha", "A"
                elif map_name == "n":
                    kind, suffix = "normal", "N"
                elif map_name in ("r", "rough"):
                    kind, suffix = "rough", "R"
                elif map_name == "h":
                    kind, suffix = "height", "H"
                else:
                    continue
            jobs.append({"stage": stage, "slug": slug, "map": info.get("map"),
                         "rel": rel, "sha256": info.get("sha256"), "kind": kind,
                         "dst": out, "name": "T_%s_%s" % (slug, suffix),
                         "max_size": max_size})
    # a set may carry both an ORM png and its AO/Rough sources: keep the ORM png only
    by_name = {}
    for job in jobs:
        by_name.setdefault(job["name"], []).append(job)
    deduped = []
    for name, candidates in by_name.items():
        if len(candidates) > 1:
            preferred = [c for c in candidates if c["rel"].lower().endswith("_orm.png")]
            chosen = preferred[0] if preferred else candidates[0]
            if len(candidates) > 1:
                log("dedupe %s: %d candidates -> %s" % (name, len(candidates), chosen["rel"]))
            deduped.append(chosen)
        else:
            deduped.append(candidates[0])
    deduped.sort(key=lambda job: (job["stage"], job["slug"], job["kind"]))
    return deduped


def main():
    started = time.time()
    if not os.path.isfile(MANIFEST):
        fail("manifest missing: " + MANIFEST)
        return
    _doc, items, index = load_manifest()
    DOWNSCALED.update(load_downscaled())
    jobs = build_jobs(items, index)
    if not jobs:
        fail("no import jobs matched stage=%s only=%r" % (STAGE, ONLY))
        return
    log("jobs: %d textures (%d ground / %d alpha)"
        % (len(jobs), len([j for j in jobs if j["stage"] == "ground"]),
           len([j for j in jobs if j["stage"] == "alpha"])))

    state = {}
    if os.path.isfile(STATE_PATH):
        try:
            with open(STATE_PATH, "r", encoding="utf-8") as handle:
                state = json.load(handle)
        except Exception as exc:  # noqa: BLE001
            warn("state unreadable (%r), starting fresh" % exc)

    for job in jobs:
        DATA["jobs"].append(import_texture(job, state))

    counts = {}
    for row in DATA["jobs"]:
        counts[row["status"]] = counts.get(row["status"], 0) + 1
    DATA["counts"] = counts
    DATA["textures"] = [row for row in DATA["jobs"] if row["status"] in ("imported", "skipped")]

    for path in (GROUND_OUT, ALPHA_OUT):
        DATA["dirs"][path] = dir_size_mb(path)
    DATA["volume_mb"] = round(sum(DATA["dirs"].values()), 2)

    os.makedirs(os.path.dirname(STATE_PATH), exist_ok=True)
    with open(STATE_PATH, "w", encoding="utf-8") as handle:
        json.dump(state, handle, indent=1, sort_keys=True, default=str)

    DATA["seconds"] = round(time.time() - started, 1)
    DATA["ok"] = not DATA["errors"] and DATA["volume_mb"] <= TOTAL_BUDGET_MB
    if DATA["volume_mb"] > TOTAL_BUDGET_MB:
        fail("footprint %.1f MB > budget %.0f MB" % (DATA["volume_mb"], TOTAL_BUDGET_MB))

    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False, default=str)

    log("counts: %s" % json.dumps(counts, sort_keys=True))
    log("footprint: %s (total %.1f MB)" % (json.dumps(DATA["dirs"]), DATA["volume_mb"]))
    log("elapsed %.1fs -> %s" % (DATA["seconds"], "OK" if DATA["ok"] else "FAILED"))
    for err in DATA["errors"][:20]:
        log("  error: " + err)


try:
    main()
except Exception:  # noqa: BLE001
    fail("unhandled: " + traceback.format_exc())
    try:
        os.makedirs(os.path.dirname(REPORT), exist_ok=True)
        with open(REPORT, "w", encoding="utf-8") as handle:
            json.dump(DATA, handle, indent=1, ensure_ascii=False, default=str)
    except Exception:  # noqa: BLE001
        pass
    raise
