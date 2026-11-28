"""world - S34: build the 4K runtime derivatives + pack the ambientCG ORM map.

The 8K source stays on G: untouched. For every set this writes
  <G:>/materials/hd/<folder>/4k/<folder>_<color|normal|orm>_4k.jpg    (4096x4096, q95)
so UE can import an explicit, verifiable 4K asset next to the 8K one
(used for the 8K-vs-4K VRAM / GPU comparison and the runtime recommendation).

ambientCG ships AO / Roughness / Metalness separately, so Metal009 gets an
`_arm_8k.png` pack first (R=AO, G=Roughness, B=Metalness - same layout as the
Poly Haven ARM and the Poliigon ORM maps).

Run (bundled Python, Pillow):
  <python> Tools/art/make_s34_4k.py
"""

import json
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s34_hd_sets as hd  # noqa: E402

from PIL import Image  # noqa: E402

Image.MAX_IMAGE_PIXELS = None

REPORT = "E:/gameset/build/s34/make_4k.json"
SIZE = 4096
JPEG_QUALITY = 95


def log(msg):
    print("S34_4K " + str(msg))


def load_rgb(path):
    im = Image.open(path)
    if im.mode != "RGB":
        im = im.convert("RGB")
    return im


def load_l(path):
    im = Image.open(path)
    if im.mode != "L":
        im = im.convert("L")
    return im


def save_jpg(im, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if im.size != (SIZE, SIZE):
        im = im.resize((SIZE, SIZE), Image.LANCZOS)
    im.save(dst, "JPEG", quality=JPEG_QUALITY, subsampling=0)


def pack_acg_orm(entry, src):
    base = hd.HD_ROOT + "/" + entry["folder"]
    out = base + "/" + entry["folder"] + "_arm_8k.png"
    if os.path.exists(out):
        log("ORM present " + out)
        return out
    if not src.get("rough") or not os.path.exists(src["rough"]):
        log("MISSING roughness map for %s" % entry["role"])
        return ""
    log("pack ORM %s" % entry["role"])
    rough = load_l(src["rough"])
    metal = load_l(src["metal"]) if src.get("metal") and os.path.exists(src["metal"]) else None
    if src.get("ao") and os.path.exists(src["ao"]):
        ao = load_l(src["ao"])
    else:
        # ambientCG Metal009 ships no AO map - a white AO channel is neutral
        ao = Image.new("L", rough.size, 255)
    size = rough.size
    if metal is None:
        metal = Image.new("L", size, 255)
    if ao.size != size or metal.size != size:
        log("size mismatch %r %r %r" % (ao.size, metal.size, rough.size))
        return ""
    merged = Image.merge("RGB", (ao, rough, metal))
    merged.save(out, "PNG", optimize=False)
    log("wrote %s (%.1f MB)" % (out, os.path.getsize(out) / 1048576.0))
    return out


def main():
    data = {"generated": [], "errors": []}
    for entry in hd.SETS:
        try:
            src = hd.source_paths(entry)
            if entry["kind"] == "ambientcg":
                orm = pack_acg_orm(entry, src)
                if not orm:
                    data["errors"].append("acg ORM pack failed: " + entry["role"])
                    continue
                src["orm"] = orm
            for key in ("color", "normal", "orm"):
                path = src.get(key, "")
                if not path or not os.path.exists(path):
                    data["errors"].append("%s missing %s source %s" % (entry["role"], key, path))
                    continue
                dst = "%s/%s/4k/%s_%s_4k.jpg" % (hd.HD_ROOT, entry["folder"], entry["folder"], key)
                im = load_rgb(path)
                save_jpg(im, dst)
                im.close()
                data["generated"].append({"role": entry["role"], "map": key, "src": path, "dst": dst,
                                          "in": os.path.getsize(path), "out": os.path.getsize(dst)})
                log("%s %s -> %s (%.1f MB)" % (entry["role"], key, dst, os.path.getsize(dst) / 1048576.0))
        except Exception as exc:  # noqa: BLE001
            data["errors"].append("%s: %r" % (entry["role"], exc))
            log("ERROR %s: %r" % (entry["role"], exc))
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as fh:
        json.dump(data, fh, indent=2, ensure_ascii=False)
    log("S34_4K_OK generated=%d errors=%d" % (len(data["generated"]), len(data["errors"])))


if __name__ == "__main__":
    main()
