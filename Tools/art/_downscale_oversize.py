"""E2a v2: bring every oversized staging source down to the 4K import cap.

Split out because two cases hit it and both need the bytes changed before import:
  * S47 baked card atlases  (4656x4096, non-POT)   -> import script reads this manifest too
  * S48 8K surface sets      (8192x8192, POT)      -> UTexture2D.max_texture_size did NOT
                                                      clamp the built size (measured: still
                                                      8192, 41 MB per map), so the bytes are
                                                      resized here instead of trusting it.

The import script still sha256-verifies the ORIGINAL staging file, then imports the derived
copy and records both hashes (build/e2a/import_state.json), so the attestation chain holds.

Run with the DSH bundled python (Pillow):
  python Tools/art/_downscale_oversize.py
"""
import hashlib
import json
import os

from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT_DIR = os.path.join(ROOT, "build", "e2a", "downscaled")
MANIFEST = os.path.join(ROOT, "build", "e2a", "downscaled_manifest.json")
CAP = 4096

S48 = os.path.join(ROOT, "ArtStaging", "S48_Materials")
S47 = os.path.join(ROOT, "ArtStaging", "S47_Vegetation")

# only these categories are imported by E2a; keep the pass bounded
S48_PREFIXES = ("ground_", "cliff_", "rock_", "bark_", "leaf_")


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def collect_targets():
    """(staging root, rel path) for every source that exceeds the cap."""
    targets = []
    for slug in ("baked_grass_gm01_tall", "baked_grass_gm01_mid", "baked_grass_gm01_large",
                 "baked_grass_gm02_e", "baked_fern_02_b", "baked_celandine_01_c",
                 "baked_shrub_01_a"):
        for fname in ("albedo.png", "alpha.png", "normal.png", "bend.png"):
            targets.append((S47, "baked_cards/%s/%s" % (slug, fname)))
    manifest = os.path.join(S48, "manifest.json")
    if os.path.isfile(manifest):
        with open(manifest, "r", encoding="utf-8") as handle:
            doc = json.load(handle)
        for item in doc.get("items") or []:
            if not str(item.get("id", "")).startswith(S48_PREFIXES):
                continue
            for entry in item.get("files") or []:
                rel = entry.get("path", "")
                if rel and rel.rsplit(".", 1)[-1].lower() in ("jpg", "jpeg", "png", "tga"):
                    targets.append((S48, rel))
    return targets


def needs_shrink(path):
    try:
        with Image.open(path) as img:
            return max(img.size) > CAP
    except Exception as exc:  # noqa: BLE001
        print("  skip", path, repr(exc))
        return False


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    result = {}
    targets = collect_targets()
    print("candidates:", len(targets))
    for stage_root, rel in targets:
        src = os.path.join(stage_root, rel.replace("/", os.sep))
        if not os.path.isfile(src):
            print("  missing", rel)
            continue
        if not needs_shrink(src):
            continue
        with Image.open(src) as img:
            width, height = img.size
            scale = CAP / float(max(width, height))
            size = (max(1, int(round(width * scale))), max(1, int(round(height * scale))))
            flat = os.path.basename(stage_root) + "_" + rel.replace("/", "_")
            dst = os.path.join(OUT_DIR, os.path.splitext(flat)[0] + ".png")
            img.convert("RGB" if img.mode in ("RGB", "CMYK") else img.mode).resize(
                size, Image.LANCZOS).save(dst, format="PNG", optimize=True)
        result[rel] = {
            "source": src,
            "source_size": [width, height],
            "source_sha256": sha256(src),
            "derived": dst,
            "derived_size": list(size),
            "derived_sha256": sha256(dst),
            "bytes_source": os.path.getsize(src),
            "bytes_derived": os.path.getsize(dst),
        }
        print("  %-52s %dx%d -> %dx%d (%.1f -> %.1f MB)"
              % (rel, width, height, size[0], size[1],
                 os.path.getsize(src) / 1e6, os.path.getsize(dst) / 1e6))
    with open(MANIFEST, "w", encoding="utf-8") as handle:
        json.dump(result, handle, indent=1, ensure_ascii=False)
    print("wrote", MANIFEST, len(result), "entries")


main()
