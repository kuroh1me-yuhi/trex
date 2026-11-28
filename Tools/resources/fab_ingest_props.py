"""把 Fab 库里下载的扫描道具（FBX + Megascans 贴图）整理成 UE 可导入的清单。

对每个 fbx/raw/*_extracted 目录：
  - 找到 *_Raw.fbx（网格）
  - 找到 8K/4K/2K 的 BaseColor / Normal / Roughness / AO / Displacement
  - 生成 2K ORM.png（R=AO, G=Roughness, B=0）
  - 写 ArtStaging/S52_Props/<slug>/manifest.json + ORM.png

只读源文件；ORM 用 2K（道具远景够用，hero 可在导入时指定 4K）。
"""
from __future__ import annotations

import json
import re
from pathlib import Path

import numpy as np
from PIL import Image

VAULT = Path(r"D:/ue/uedownload/VaultCache/FabLibrary")
OUT = Path("ArtStaging/S52_Props")
ORM_EDGE = 2048


def find_map(extracted: Path, token: str) -> Path | None:
    for p in extracted.iterdir():
        if p.is_file() and token.lower() in p.name.lower() and p.suffix.lower() in (".jpg", ".png", ".tga"):
            return p
    return None


def load_gray(path: Path, size: int) -> np.ndarray:
    img = Image.open(path)
    try:  # JPEG 8K -> 小尺寸解码（draft 只对 JPEG 生效，能省 10-16 倍时间）
        img.draft("L", (size, size))
    except Exception:  # noqa: BLE001
        pass
    img = img.convert("L")
    img = img.resize((size, size), Image.BILINEAR)
    return np.asarray(img, dtype=np.uint8)


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    index = []
    for asset in sorted(VAULT.iterdir()):
        if not asset.is_dir():
            continue
        fbx = next(asset.rglob("*_Raw.fbx"), None)
        if fbx is None:
            continue
        extracted = fbx.parent
        base = find_map(extracted, "BaseColor")
        if base is None:
            continue
        normal = find_map(extracted, "Normal")
        rough = find_map(extracted, "Roughness")
        ao = find_map(extracted, "AO")
        height = find_map(extracted, "Displacement")
        slug = re.sub(r"[^a-z0-9]+", "_", asset.name.split("-")[0].lower()).strip("_")
        suffix = asset.name.rsplit("-", 1)[-1][:8]
        slug = slug + "_" + suffix
        out_dir = OUT / slug
        out_dir.mkdir(parents=True, exist_ok=True)
        orm_path = out_dir / "ORM.png"
        note = "no AO/Roughness"
        if ao is not None and (rough is not None or find_map(extracted, "Gloss") is not None):
            size = ORM_EDGE
            a = load_gray(ao, size)
            if rough is not None:
                r = load_gray(rough, size)
                note = "packed AO+Roughness"
            else:
                g = load_gray(find_map(extracted, "Gloss"), size)
                r = (255 - g).astype(np.uint8)
                note = "packed AO+(255-Gloss)"
            orm = np.zeros((size, size, 3), dtype=np.uint8)
            orm[..., 0] = a
            orm[..., 1] = r
            Image.fromarray(orm, "RGB").save(orm_path, optimize=True)
        entry = {
            "slug": slug,
            "source_asset": asset.name,
            "fbx": str(fbx),
            "basecolor": str(base),
            "normal": str(normal) if normal else None,
            "height": str(height) if height else None,
            "orm": str(orm_path) if orm_path.exists() else None,
            "orm_note": note,
            "import_resolution_suggested": 2048,
            "kind": "scanned_prop",
        }
        (out_dir / "manifest.json").write_text(json.dumps(entry, ensure_ascii=False, indent=2), encoding="utf-8")
        index.append(entry)
        print(f"{slug:52} {note}")
    (OUT / "index.json").write_text(json.dumps(index, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"\nprops: {len(index)}  index: {OUT / 'index.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
