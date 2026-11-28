"""world - E2c: pre-shrink the S50 staging sources to the import budget (Pillow, no UE).

Why this exists: UE's `max_texture_size` is applied at texture *build* time and cannot be
read back in a `-nullrhi` editor, so "imported at 4K" would be an unverifiable claim. Shrinking
the file first makes the imported resolution a property of the bytes we hand the importer.

  A. grass_ground 8K -> 4096  (D / N kept as JPG quality 95, ORM / Height / Mask kept lossless PNG)
  B. grass_alpha  4K -> 2048  (all maps stay lossless PNG)

Every derived file records the *original* sha256 (from ArtStaging/S50_Grass/manifest.json) and
its own sha256, so import_env_e2c.py can pin both the staging source and the imported bytes.

Run with a normal python (Pillow required), NOT with the engine python:
  python Tools/art/_e2c_downscale.py [--force]

Writes build/e2c/downscaled_manifest.json + build/e2c/downscaled/<slug>/<map>.<ext>
"""
from __future__ import print_function

import argparse
import hashlib
import json
import os
import sys
import time

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    print("Pillow is required (pip install pillow)")
    raise

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.abspath(os.path.join(HERE, "..", ".."))
S50 = os.path.join(PROJECT, "ArtStaging", "S50_Grass").replace("\\", "/")
MANIFEST = S50 + "/manifest.json"
OUT_DIR = os.path.join(PROJECT, "build", "e2c", "downscaled").replace("\\", "/")
OUT_MANIFEST = os.path.join(PROJECT, "build", "e2c", "downscaled_manifest.json").replace("\\", "/")

GROUND_MAX = 4096
ALPHA_MAX = 2048
JPG_QUALITY = 95
KEEP_LOSSLESS = ("orm", "height", "mask", "alpha")


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def map_key(entry):
    name = (entry.get("map") or "").lower()
    if name == "diffuse":
        return "albedo"
    if name in ("nor_dx", "normal"):
        return "normal"
    if name in ("orm", "arm"):
        return "orm"
    if name == "displacement":
        return "height"
    if name == "mask":
        return "mask"
    if name == "d":
        return "albedo"
    if name == "a":
        return "alpha"
    if name == "n":
        return "normal"
    if name in ("r", "rough"):
        return "rough"
    if name == "h":
        return "height"
    return None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--force", action="store_true", help="re-derive even if the file exists")
    args = parser.parse_args()

    with open(MANIFEST, "r", encoding="utf-8") as handle:
        doc = json.load(handle)

    sets = []
    for item in doc.get("items") or []:
        if item.get("category") not in ("grass_ground", "grass_alpha"):
            continue
        sets.append(item)

    os.makedirs(OUT_DIR, exist_ok=True)
    derived = {}
    jobs = 0
    skipped = 0
    errors = []
    started = time.time()
    for item in sets:
        slug = item["id"]
        stage = "ground" if item["category"] == "grass_ground" else "alpha"
        target = GROUND_MAX if stage == "ground" else ALPHA_MAX
        for entry in item.get("files") or []:
            rel = entry["path"]
            key = map_key(entry)
            if key is None:
                continue
            src = os.path.join(S50.replace("/", os.sep), rel.replace("/", os.sep))
            if not os.path.isfile(src):
                errors.append("missing source %s" % rel)
                continue
            name, ext = os.path.splitext(os.path.basename(rel))
            ext = ext.lower()
            lossless = key in KEEP_LOSSLESS or ext == ".png"
            out_ext = ".png" if lossless else ".jpg"
            out_path = os.path.join(OUT_DIR, slug, name + out_ext)
            rec = {"slug": slug, "stage": stage, "rel": rel, "map": key,
                   "source": src, "derived": out_path.replace("\\", "/"),
                   "source_format": ext.lstrip("."), "derived_format": out_ext.lstrip("."),
                   "source_sha256": entry.get("sha256")}
            if os.path.isfile(out_path) and not args.force:
                try:
                    with Image.open(out_path) as probe:
                        rec["derived_size"] = [probe.width, probe.height]
                    rec["source_size"] = [entry.get("width"), entry.get("height")]
                    rec["derived_sha256"] = sha256_file(out_path)
                    derived[rel] = rec
                    skipped += 1
                    continue
                except Exception as exc:  # noqa: BLE001
                    print("re-derive %s (%r)" % (out_path, exc))
            try:
                os.makedirs(os.path.dirname(out_path), exist_ok=True)
                with Image.open(src) as image:
                    width, height = image.size
                    scale = float(target) / float(max(width, height))
                    if scale >= 1.0:
                        new_size = (width, height)
                    else:
                        new_size = (max(1, int(round(width * scale))),
                                    max(1, int(round(height * scale))))
                    mode = image.mode
                    if lossless and mode not in ("RGB", "L", "LA", "RGBA"):
                        image = image.convert("RGBA" if "A" in mode else "RGB")
                        mode = image.mode
                    reduced = image.resize(new_size, Image.LANCZOS) if new_size != (width, height) \
                        else image.copy()
                save_kwargs = {}
                if out_ext == ".jpg":
                    if reduced.mode not in ("RGB", "L"):
                        reduced = reduced.convert("RGB")
                    save_kwargs = {"quality": JPG_QUALITY, "optimize": True}
                else:
                    save_kwargs = {"optimize": True}
                reduced.save(out_path, **save_kwargs)
                rec["source_size"] = [width, height]
                rec["derived_size"] = list(reduced.size)
                rec["derived_sha256"] = sha256_file(out_path)
                derived[rel] = rec
                jobs += 1
                print("derived %-52s %sx%s -> %sx%s %s" %
                      (rel.split("/")[-1], width, height, reduced.size[0], reduced.size[1],
                       "png" if lossless else "jpg"))
            except Exception as exc:  # noqa: BLE001
                errors.append("%s: %r" % (rel, exc))

    payload = {"generated": time.strftime("%Y-%m-%dT%H:%M:%S"),
               "ground_max": GROUND_MAX, "alpha_max": ALPHA_MAX,
               "jpg_quality": JPG_QUALITY,
               "sets": len(sets), "files": len(derived),
               "derived_now": jobs, "reused": skipped, "errors": errors,
               "seconds": round(time.time() - started, 1),
               "entries": derived}
    os.makedirs(os.path.dirname(OUT_MANIFEST), exist_ok=True)
    with open(OUT_MANIFEST, "w", encoding="utf-8") as handle:
        json.dump(payload, handle, indent=1, sort_keys=True)
    total_mb = 0.0
    for rec in derived.values():
        try:
            total_mb += os.path.getsize(rec["derived"]) / (1024.0 * 1024.0)
        except OSError:
            pass
    print("E2C_DOWNSCALE sets=%d files=%d new=%d reused=%d errors=%d %.1f MB in %.1fs"
          % (len(sets), len(derived), jobs, skipped, len(errors), total_mb, payload["seconds"]))
    for err in errors[:10]:
        print("  error: " + err)
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())
