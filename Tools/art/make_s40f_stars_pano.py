"""Convert the CC0 Poly Haven star HDRI (Radiance .hdr, equirectangular) into an
8-bit equirectangular PNG that Unreal can import as a plain Texture2D.

Why: UE 5.8 imports a .hdr as a TextureCube, and a cube sample driven by
PixelNormalWS on the sky sphere refused to connect through the Python material
API (MaterialEditingLibrary.connect_material_expressions), which left the sphere
sampling the cube with the mesh UVs -> the panorama's ground half was smeared
across the whole sky. Sampling an equirect Texture2D with the sphere's own UVs
is deterministic and needs no direction math.

Usage (headless):
  blender.exe -b -P Tools/art/make_s40f_stars_pano.py -- <input.hdr> <output.png>
"""

import sys
import os

import bpy
import numpy as np

argv = sys.argv
argv = argv[argv.index("--") + 1:] if "--" in argv else []
if len(argv) < 2:
    raise SystemExit("usage: blender -b -P make_s40f_stars_pano.py -- <in.hdr> <out.png>")

src_path, dst_path = argv[0], argv[1]
if not os.path.exists(src_path):
    raise SystemExit("missing input: %s" % src_path)

img = bpy.data.images.load(src_path, check_existing=False)
width, height = img.size
print("S40F_PANO load %s %dx%d float=%s" % (src_path, width, height, img.is_float))

pixels = np.empty(width * height * 4, dtype=np.float32)
img.pixels.foreach_get(pixels)
rgba = pixels.reshape(height, width, 4)

# Measured on the source (see build/s40f_band_stats.py): the lower buffer rows
# carry the sky (mean ~0.07, bright stars up to 1600.0) while the upper rows are
# the dark meadow/treeline. Keep the sky rows, drop the ground, then flip so the
# sky ends up in the upper half of the PNG that the sphere UVs sample.
rgb = rgba[:, :, :3]
rgb = np.clip(rgb, 0.0, None)
rgb = rgb * 2.0
rgb = rgb / (1.0 + rgb * 0.35)

band = np.linspace(0.0, 1.0, height, dtype=np.float32)[:, None, None]
ground = np.clip((0.54 - band) / 0.08, 0.0, 1.0)  # 1 in ground rows, 0 in sky rows
rgb = rgb * (1.0 - ground)

rgb = rgb[::-1, :, :]

out = np.empty((height, width, 4), dtype=np.float32)
out[:, :, :3] = rgb
out[:, :, 3] = 1.0

pano = bpy.data.images.new("S40fStarsPano", width=width, height=height, alpha=False)
pano.pixels.foreach_set(out.reshape(-1))
pano.file_format = "PNG"
pano.filepath_raw = dst_path
pano.save()
print("S40F_PANO saved %s" % dst_path)
