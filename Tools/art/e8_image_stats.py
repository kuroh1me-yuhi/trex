"""world - E8: image statistics for the final four 1080p evidence shots (+ their _before).

No numpy / no PIL on this machine, so the PNG is decoded with zlib + the five PNG filters and
the statistics are accumulated on a 1-in-4 pixel lattice (every 2nd row, every 2nd column,
i.e. 25 % of the frame). The lattice is uniform, so the numbers are comparable image to image;
the report says so explicitly.

Reported per image:
  mean RGB (0-255 and 0-1), mean/p05/p25/p50/p75/p95 luminance (Rec.709 on sRGB-decoded values,
  0..1 linear), mean/median HSV saturation, "green ratio" (share of pixels whose hue is 70-170
  deg with saturation >= 0.12 and value >= 0.08), plus a coarse sky/ground split (top 1/3 vs
  bottom 2/3) so a dusk shot can be compared with a noon shot.

Usage:
  python Tools/art/e8_image_stats.py label=path [label=path ...] [--out build/e8/image_stats.json]
                                                [--md build/e8/image_stats.md]
"""
import argparse
import json
import math
import os
import struct
import sys
import zlib


# ---------------------------------------------------------------- PNG decode
def read_png(path):
    """8-bit RGB/RGBA, non-interlaced PNG -> (width, height, channels, bytearray RGB rows)."""
    with open(path, "rb") as handle:
        data = handle.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("%s: not a PNG" % path)
    pos = 8
    width = height = None
    color_type = None
    bit_depth = None
    interlace = 0
    idat = bytearray()
    while pos + 8 <= len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        ctype = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, _comp, _filt, interlace = struct.unpack(
                ">IIBBBBB", chunk)
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
    if bit_depth != 8 or color_type not in (2, 6) or interlace != 0:
        raise ValueError("%s: unsupported PNG (bit_depth=%s color_type=%s interlace=%s)"
                         % (path, bit_depth, color_type, interlace))
    channels = 3 if color_type == 2 else 4
    raw = zlib.decompress(bytes(idat))
    stride = width * channels
    out = bytearray(height * stride)
    prev = bytearray(stride)
    src = 0
    for y in range(height):
        ftype = raw[src]
        src += 1
        row = bytearray(raw[src:src + stride])
        src += stride
        if ftype == 1:  # Sub
            for i in range(channels, stride):
                row[i] = (row[i] + row[i - channels]) & 0xFF
        elif ftype == 2:  # Up
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:  # Average
            for i in range(channels):
                row[i] = (row[i] + (prev[i] >> 1)) & 0xFF
            for i in range(channels, stride):
                row[i] = (row[i] + ((row[i - channels] + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:  # Paeth
            for i in range(channels):
                row[i] = (row[i] + prev[i]) & 0xFF
            for i in range(channels, stride):
                a = row[i - channels]
                b = prev[i]
                c = prev[i - channels]
                p = a + b - c
                pa = abs(p - a)
                pb = abs(p - b)
                pc = abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        out[y * stride:(y + 1) * stride] = row
        prev = row
    return width, height, channels, out


def srgb_to_linear(value01):
    return value01 / 12.92 if value01 <= 0.04045 else ((value01 + 0.055) / 1.055) ** 2.4


def percentile_from_hist(hist, total, fraction):
    if total <= 0:
        return 0.0
    target = fraction * total
    seen = 0
    for index in range(len(hist)):
        seen += hist[index]
        if seen >= target:
            return index / 255.0
    return 1.0


def stats_for(path):
    width, height, channels, pixels = read_png(path)
    stride = width * channels
    sum_r = sum_g = sum_b = 0
    count = 0
    lum_hist = [0] * 256
    sat_hist = [0] * 256
    sum_sat = 0.0
    green = 0
    sky_lum = 0.0
    sky_n = 0
    ground_lum = 0.0
    ground_n = 0
    sky_green = 0
    ground_green = 0
    sky_limit = height // 3
    for y in range(0, height, 2):
        base = y * stride
        for x in range(0, width, 2):
            index = base + x * channels
            r = pixels[index]
            g = pixels[index + 1]
            b = pixels[index + 2]
            sum_r += r
            sum_g += g
            sum_b += b
            count += 1
            # Rec.709 luminance on sRGB-decoded values (0..1 linear)
            lum = (0.2126 * srgb_to_linear(r / 255.0) + 0.7152 * srgb_to_linear(g / 255.0) +
                   0.0722 * srgb_to_linear(b / 255.0))
            lum_hist[min(255, int(lum * 255.0))] += 1
            mx = max(r, g, b)
            mn = min(r, g, b)
            sat = 0.0 if mx == 0 else (mx - mn) / float(mx)
            sum_sat += sat
            sat_hist[min(255, int(sat * 255.0))] += 1
            is_green = 0
            if mx > 0:
                # hue only needs the max channel to be green for a 70-170 deg band
                if g == mx and sat >= 0.12 and (g / 255.0) >= 0.08:
                    is_green = 1
            if is_green:
                green += 1
            if y < sky_limit:
                sky_lum += lum
                sky_n += 1
                sky_green += is_green
            else:
                ground_lum += lum
                ground_n += 1
                ground_green += is_green
    if count == 0:
        raise ValueError("%s: empty image" % path)
    mean_lum = sum(lum_hist[i] * (i / 255.0) for i in range(256)) / float(count)
    return {
        "path": os.path.relpath(path).replace("\\", "/"),
        "size": [width, height],
        "sample_lattice": "every 2nd row/column (25 % of the frame)",
        "samples": count,
        "mean_rgb_0_255": [round(sum_r / count, 2), round(sum_g / count, 2), round(sum_b / count, 2)],
        "mean_rgb_0_1": [round(sum_r / count / 255.0, 4), round(sum_g / count / 255.0, 4),
                         round(sum_b / count / 255.0, 4)],
        "mean_luminance": round(mean_lum, 4),
        "luminance_p05": round(percentile_from_hist(lum_hist, count, 0.05), 4),
        "luminance_p25": round(percentile_from_hist(lum_hist, count, 0.25), 4),
        "luminance_p50": round(percentile_from_hist(lum_hist, count, 0.50), 4),
        "luminance_p75": round(percentile_from_hist(lum_hist, count, 0.75), 4),
        "luminance_p95": round(percentile_from_hist(lum_hist, count, 0.95), 4),
        "mean_saturation": round(sum_sat / count, 4),
        "median_saturation": round(percentile_from_hist(sat_hist, count, 0.50), 4),
        "green_ratio": round(green / float(count), 4),
        "sky_top_third": {
            "mean_luminance": round(sky_lum / sky_n, 4) if sky_n else None,
            "green_ratio": round(sky_green / float(sky_n), 4) if sky_n else None,
        },
        "ground_bottom_2_3": {
            "mean_luminance": round(ground_lum / ground_n, 4) if ground_n else None,
            "green_ratio": round(ground_green / float(ground_n), 4) if ground_n else None,
        },
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("items", nargs="*", help="label=path")
    parser.add_argument("--out", default="build/e8/image_stats.json")
    parser.add_argument("--md", default="build/e8/image_stats.md")
    args = parser.parse_args()
    results = []
    for item in args.items:
        if "=" not in item:
            raise SystemExit("bad item (need label=path): %s" % item)
        label, path = item.split("=", 1)
        if not os.path.exists(path):
            print("MISSING %s" % path, file=sys.stderr)
            continue
        info = stats_for(path)
        info["label"] = label
        results.append(info)
        print("E8STATS %-22s mean_rgb=(%6.1f %6.1f %6.1f) lum=%.3f p50=%.3f sat=%.3f green=%.3f"
              % (label, info["mean_rgb_0_255"][0], info["mean_rgb_0_255"][1],
                 info["mean_rgb_0_255"][2], info["mean_luminance"], info["luminance_p50"],
                 info["mean_saturation"], info["green_ratio"]))
    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as handle:
        json.dump({"images": results}, handle, indent=2)
    lines = [
        "| 图 | mean RGB (0-255) | 亮度 mean | p05 | p50 | p95 | 饱和度 mean | 绿色占比 |",
        "| --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for info in results:
        rgb = info["mean_rgb_0_255"]
        lines.append("| %s | %.1f / %.1f / %.1f | %.3f | %.3f | %.3f | %.3f | %.3f | %.1f%% |"
                     % (info["label"], rgb[0], rgb[1], rgb[2], info["mean_luminance"],
                        info["luminance_p05"], info["luminance_p50"], info["luminance_p95"],
                        info["mean_saturation"], 100.0 * info["green_ratio"]))
    with open(args.md, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")
    print("wrote %s / %s (%d images)" % (args.out, args.md, len(results)))


main()
