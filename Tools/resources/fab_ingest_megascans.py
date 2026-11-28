"""把 Fab 库里已下载的 Megascans texture-set 整理成 UE 可导入的 PBR 清单。

输入：VaultCache/FabLibrary/<Asset>-<id>/texture-set/{raw,mid,high}/**/*_extracted/*
输出：
  ArtStaging/S51_Megascans/<slug>/ORM.png        （R=AO, G=Roughness, B=0，4K）
  ArtStaging/S51_Megascans/<slug>/manifest.json  （指向源图 + 生成物 + 尺寸）
  ArtStaging/S51_Megascans/index.json            （全部套数汇总）

只读源文件、不复制大图（省盘），只生成 ORM。
"""
from __future__ import annotations

import json
import re
from pathlib import Path

import numpy as np
from PIL import Image

VAULT = Path(r"D:/ue/uedownload/VaultCache/FabLibrary")
OUT = Path("ArtStaging/S51_Megascans")
MAX_EDGE = 4096

MAP_KEYS = {
    "basecolor": "D",
    "albedo": "D",
    "normal": "N",
    "roughness": "R",
    "ao": "AO",
    "displacement": "H",
    "height": "H",
    "gloss": "Gloss",
    "cavity": "Cavity",
    "specular": "Specular",
    "bump": "Bump",
}


def classify(name: str) -> str | None:
    low = name.lower()
    for key, tag in MAP_KEYS.items():
        if key in low:
            return tag
    return None


def pick_resolution_dir(asset_dir: Path) -> Path | None:
    tex = asset_dir / "texture-set"
    if not tex.is_dir():
        return None
    candidates = []
    for extracted in tex.rglob("*_extracted"):
        if not extracted.is_dir():
            continue
        rank = 0
        low = str(extracted).lower()
        for idx, token in enumerate(("8k", "4k", "2k", "1k")):
            if token in low:
                rank = 8 - idx
                break
        candidates.append((rank, extracted))
    if not candidates:
        return None
    candidates.sort(key=lambda x: -x[0])
    return candidates[0][1]


def load_gray(path: Path, size: int) -> np.ndarray:
    img = Image.open(path).convert("L")
    if max(img.size) > size:
        img = img.resize((size, size), Image.LANCZOS)
    elif img.size != (size, size):
        img = img.resize((size, size), Image.LANCZOS)
    return np.asarray(img, dtype=np.uint8)


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    index = []
    if not VAULT.is_dir():
        print("vault missing:", VAULT)
        return 1
    for asset in sorted(VAULT.iterdir()):
        if not asset.is_dir():
            continue
        ex = pick_resolution_dir(asset)
        if ex is None:
            continue
        files = [p for p in ex.iterdir() if p.is_file()]
        maps: dict[str, Path] = {}
        for p in files:
            tag = classify(p.name)
            if tag and tag not in maps:
                maps[tag] = p
        if "D" not in maps:
            continue
        base = re.sub(r"[^a-z0-9]+", "_", asset.name.split("-")[0].lower()).strip("_")
        suffix = asset.name.rsplit("-", 1)[-1][:8]
        slug = base + "_" + suffix
        out_dir = OUT / slug
        out_dir.mkdir(parents=True, exist_ok=True)
        w, h = Image.open(maps["D"]).size
        size = min(max(w, h), MAX_EDGE)
        orm_path = out_dir / "ORM.png"
        if "AO" in maps and ("R" in maps or "Gloss" in maps):
            ao = load_gray(maps["AO"], size)
            if "R" in maps:
                rough = load_gray(maps["R"], size)
            else:
                gloss = load_gray(maps["Gloss"], size)
                rough = 255 - gloss
            orm = np.zeros((size, size, 3), dtype=np.uint8)
            orm[..., 0] = ao
            orm[..., 1] = rough
            Image.fromarray(orm, "RGB").save(orm_path, optimize=True)
            orm_note = "packed from AO + Roughness" if "R" in maps else "packed from AO + (255-Gloss)"
        else:
            orm_note = "missing AO/Roughness; ORM not generated"
        entry = {
            "slug": slug,
            "source_dir": str(ex),
            "source_asset": asset.name,
            "resolution_source": [w, h],
            "import_resolution_suggested": 4096,
            "maps": {k: str(v) for k, v in sorted(maps.items())},
            "orm": str(orm_path) if orm_path.exists() else None,
            "orm_note": orm_note,
            "normal_convention": "megascans-normal (check green channel; UE wants DirectX)",
        }
        (out_dir / "manifest.json").write_text(json.dumps(entry, ensure_ascii=False, indent=2),
                                              encoding="utf-8")
        index.append(entry)
        print(f"{slug:26} {w}x{h} -> ORM {size}px  maps={','.join(sorted(maps))}")
    (OUT / "index.json").write_text(json.dumps(index, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"\nsets: {len(index)}  index: {OUT / 'index.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
