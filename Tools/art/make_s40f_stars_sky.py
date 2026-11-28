"""Turn the sky half of the stars panorama into a full-coverage starfield.

The Poly Haven night HDRI is a real photo with a treeline and a meadow in one
half. For a scene floating above the planet only the sky is wanted, and the sky
half alone would leave the sphere's other pole black. This script crops the
star-rich band from the already tone-mapped panorama and cross-fades copies of it
(alternating horizontal offsets) so the sphere shows stars in every direction
without obvious repeats or seams.

Input / output: Art/S40f/stars/stars_pano_8k.png (8192 x 4096).
Run with: python Tools/art/make_s40f_stars_sky.py
"""

import os

from PIL import Image

ROOT = r"E:\gameset"
PANO = os.path.join(ROOT, "Art", "S40f", "stars", "stars_pano_8k.png")
SKY = os.path.join(ROOT, "Art", "S40f", "stars", "stars_sky_8k.png")

# The tone-mapped panorama has the treeline near its middle; the Milky Way and the
# densest star field sit below it. Rows 68%..100% are pure sky.
CROP_TOP = 0.68
FADE = 320  # rows of vertical cross-fade between copies

img = Image.open(PANO).convert("RGB")
width, height = img.size
band = img.crop((0, int(height * CROP_TOP), width, height))
band_h = band.size[1]
step = band_h - FADE

out = Image.new("RGB", (width, height))
y = -FADE
copy_index = 0
while y < height:
    shifted = Image.new("RGB", (width, band_h))
    dx = (copy_index * width // 3) % width
    shifted.paste(band, (dx, 0))
    shifted.paste(band, (dx - width, 0))

    mask = Image.new("L", (width, band_h), 255)
    ramp = Image.new("L", (1, FADE))
    for i in range(FADE):
        ramp.putpixel((0, i), int(255 * i / FADE))
    mask.paste(ramp.resize((width, FADE)), (0, 0))
    mask.paste(Image.eval(ramp.transpose(Image.FLIP_TOP_BOTTOM).resize((width, FADE)),
                          lambda v: v), (0, band_h - FADE))

    out.paste(shifted, (0, y), mask)
    y += step
    copy_index += 1

out.save(SKY)
print("S40F_SKY tiled %dx%d from %dx%d band -> %s" %
      (width, height, width, band_h, SKY))
