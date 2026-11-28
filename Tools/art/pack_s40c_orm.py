# -*- coding: utf-8 -*-
"""Pack ambientCG AO/Roughness/Metalness grayscale maps into one ORM texture.

M_HD_Surface (Content/Realistic/Materials/HD) is a triplanar parent material that
takes a single `T_ORM` texture: R=AO, G=Roughness, B=Metallic.  ambientCG ships
those three channels as separate grayscale JPGs, so they get packed here with PIL
and the resulting PNG is imported by Tools/art/make_s40c_assets.py.

This is channel packing of the original CC0 maps (no art is drawn): the corridor
walls/floor/ceiling are box meshes without per-face UVs, so a triplanar parent is
the only way to keep the texel density constant instead of smearing one 2K map
over a 48 m floor.

Run with the DSH runtime python (it is the only interpreter here with Pillow):
  C:\\Users\\user\\.dsh\\dsh-runtimes\\dsh-next-primary-runtime\\dependencies\\python\\python.exe
"""
import os
import sys

from PIL import Image

SRC = r"E:\ResourceLibrary\materials"
OUT = r"E:\gameset\Tools\art\sources\s40c\orm"

# key -> (folder, filename stem)
SETS = [
    ("Concrete042C", "acg_Concrete042C_2K", "Concrete042C_2K-JPG"),
    ("PaintedMetal016", "acg_PaintedMetal016_2K", "PaintedMetal016_2K-JPG"),
    ("CorrugatedSteel009", "acg_CorrugatedSteel009_2K", "CorrugatedSteel009_2K-JPG"),
    ("Metal041B", "acg_Metal041B_2K", "Metal041B_2K-JPG"),
    ("Metal032", "acg_Metal032_2K", "Metal032_2K-JPG"),
    ("Metal064", "acg_Metal064_2K", "Metal064_2K-JPG"),
]


def load(path, allow_missing=False):
    if not os.path.exists(path):
        if allow_missing:
            return None
        raise IOError("missing %s" % path)
    return Image.open(path).convert("L")


def main():
    if not os.path.exists(OUT):
        os.makedirs(OUT)
    done = []
    for key, folder, stem in SETS:
        base = os.path.join(SRC, folder)
        rough = load(os.path.join(base, "%s_Roughness.jpg" % stem))
        metal = load(os.path.join(base, "%s_Metalness.jpg" % stem))
        # a few ambientCG metal sets ship without an occlusion map: white = 1.0
        ao = load(os.path.join(base, "%s_AmbientOcclusion.jpg" % stem),
                  allow_missing=True)
        if ao is None:
            ao = Image.new("L", rough.size, 255)
        size = rough.size
        if metal.size != size or ao.size != size:
            raise IOError("size mismatch for %s" % key)
        orm = Image.merge("RGB", (ao, rough, metal))
        path = os.path.join(OUT, "T_S40C_%s_ORM.png" % key)
        orm.save(path)
        done.append("%s %dx%d %d B" % (key, size[0], size[1], os.path.getsize(path)))
        print("ORM %s -> %s" % (key, path))
    print("S40C_ORM_OK count=%d" % len(done))
    for line in done:
        print("  " + line)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:  # noqa: BLE001
        print("S40C_ORM_ERROR %s: %s" % (type(exc).__name__, exc))
        sys.exit(1)
