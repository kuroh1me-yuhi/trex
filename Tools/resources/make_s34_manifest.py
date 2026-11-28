"""world - S34: audit every downloaded HD package on G: and write the manifest.

Reads only G: and writes
  G:\\ResourceLibrary\\materials\\hd\\MANIFEST.json
  G:\\ResourceLibrary\\materials\\hd\\MANIFEST.md
  E:\\gameset\\Art\\Imported\\Realistic\\S34_SOURCE.md   (repo copy, no binary data)

Run: <python> Tools/resources/make_s34_manifest.py
"""

import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "art"))
import s34_hd_sets as hd  # noqa: E402

from PIL import Image  # noqa: E402

Image.MAX_IMAGE_PIXELS = None

ROOT = hd.HD_ROOT
REPO_DOC = "E:/gameset/Art/Imported/Realistic/S34_SOURCE.md"


def log(msg):
    print("S34_MANIFEST " + str(msg))


def image_size(path):
    low = path.lower()
    if low.endswith((".jpg", ".jpeg", ".png")):
        try:
            with Image.open(path) as im:
                return list(im.size)
        except Exception:  # noqa: BLE001
            return None
    if low.endswith((".exr", ".tif", ".tiff")):
        return "8192 (16-bit source)"
    return None


def folder_meta():
    meta = {}
    for entry in hd.SETS:
        meta[entry["folder"]] = {
            "role": entry["role"], "source": entry["source"], "license": entry["license"],
            "author": entry["author"], "res": entry["res"], "note": entry["note"],
            "imported": True,
        }
    for entry in hd.EXTRA_DOWNLOADED:
        meta[entry["folder"]] = {
            "role": "-", "source": entry["source"], "license": entry["license"],
            "author": "-", "res": 8192, "note": entry["note"], "imported": False,
        }
    return meta


def main():
    meta = folder_meta()
    data = {"root": ROOT, "folders": [], "totals": {"bytes": 0, "files": 0}}
    for name in sorted(os.listdir(ROOT)):
        path = os.path.join(ROOT, name)
        if not os.path.isdir(path):
            continue
        info = meta.get(name, {"role": "-", "source": "(unknown)", "license": "(unknown)",
                               "author": "-", "res": None, "note": "not in S34 table",
                               "imported": False})
        files = []
        total = 0
        for dirpath, _dirs, names in os.walk(path):
            for fn in sorted(names):
                fp = os.path.join(dirpath, fn)
                if not os.path.isfile(fp) or fn in (".extracted",):
                    continue
                size = os.path.getsize(fp)
                total += size
                files.append({
                    "rel": os.path.relpath(fp, path).replace("\\", "/"),
                    "bytes": size,
                    "size": image_size(fp),
                })
        rec = dict(info)
        rec.update({"folder": name, "bytes": total, "fileCount": len(files), "files": files})
        data["folders"].append(rec)
        data["totals"]["bytes"] += total
        data["totals"]["files"] += len(files)

    os.makedirs(ROOT, exist_ok=True)
    with open(os.path.join(ROOT, "MANIFEST.json"), "w", encoding="utf-8") as fh:
        json.dump(data, fh, indent=2, ensure_ascii=False)

    lines = ["# S34 HD 材质清点清单", "",
             "根目录：`G:\\ResourceLibrary\\materials\\hd\\`（U 盘，110 GB 可用，不进 git）。", "",
             "| 资产 | 用途 | 来源 | 许可 | 贴图分辨率 | 大小 | 已导入 UE |",
             "|---|---|---|---|---|---:|---|"]
    for rec in data["folders"]:
        lines.append("| %s | %s | %s | %s | %s | %.1f MB | %s |" % (
            rec["folder"], rec["role"], rec["source"], rec["license"],
            rec["res"] or "-", rec["bytes"] / 1048576.0, "是" if rec["imported"] else "否（G: 保留）"))
    lines.append("")
    lines.append("合计 **%d 个文件 / %.2f GB**。" % (data["totals"]["files"], data["totals"]["bytes"] / 1073741824.0))
    lines.append("")
    lines.append("## 逐文件分辨率")
    lines.append("")
    for rec in data["folders"]:
        lines.append("### %s" % rec["folder"])
        lines.append("")
        lines.append("| 文件 | 大小 (MB) | 分辨率 |")
        lines.append("|---|---:|---|")
        for f in rec["files"]:
            lines.append("| `%s` | %.1f | %s |" % (f["rel"], f["bytes"] / 1048576.0, f["size"] or "-"))
        lines.append("")
    with open(os.path.join(ROOT, "MANIFEST.md"), "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")

    write_repo_doc(data)
    log("folders=%d files=%d total=%.2f GB" % (
        len(data["folders"]), data["totals"]["files"], data["totals"]["bytes"] / 1073741824.0))


def write_repo_doc(data):
    lines = ["# S34 高清材质来源（HD，8K 优先）", "",
             "原始包在 `G:\\ResourceLibrary\\materials\\hd\\`（U 盘，不进 git）；完整逐文件大小/分辨率见",
             "[`MANIFEST.md`](../../../../G:/ResourceLibrary/materials/hd/MANIFEST.md)（脚本生成）。", "",
             "## 许可", "",
             "- **Poly Haven / ambientCG：CC0**，可商用/修改/再分发（仍保留来源页以便追溯）；",
             "- **Poliigon：付费授权**（用户已购买下载）。仅用于本项目，**不随仓库/发行包再分发**；",
             "  `.uasset` 进仓库只作为本项目资产（与用户既有授权一致），来源包留在 G:。",
             "- `HDR-环境天空_4k.hdr` 为用户下载文件，**原始许可未确认**，仅本地项目使用，不随包分发。",
             "", "## 清点（G:）", "",
             "| 资产 | 来源 | 许可 | 分辨率 | 大小 | UE 导入 |", "|---|---|---|---|---:|---|"]
    for rec in data["folders"]:
        lines.append("| `%s` | %s | %s | %s | %.1f MB | %s |" % (
            rec["folder"], rec["source"], rec["license"], rec["res"] or "-",
            rec["bytes"] / 1048576.0, "是" if rec["imported"] else "否（G: 保留）"))
    lines.append("")
    lines.append("合计 **%d 文件 / %.2f GB**。" % (data["totals"]["files"], data["totals"]["bytes"] / 1073741824.0))
    lines.append("")
    lines.append("## 下载（8K，Poly Haven 优先 / CC0）")
    lines.append("")
    lines.append("```powershell")
    lines.append("powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\resources\\fetch_s34_hd.ps1")
    lines.append("# 4K 运行时派生 + ambientCG ORM 打包：")
    lines.append("<python> Tools\\art\\make_s34_4k.py")
    lines.append("```")
    lines.append("")
    lines.append("Poly Haven 8K 走 API `https://api.polyhaven.com/files/<id>` 的 **8k JPG** 直链")
    lines.append("（`diff` / `nor_dx` / `arm`，`arm` = AO/Rough/Metal 打包，正好对应 UE ORM）；")
    lines.append("ambientCG `Metal009_8K-JPG.zip` 只有 Color/Normal/Roughness/Metalness（无 AO），")
    lines.append("由 `make_s34_4k.py` 打包 `Metal009_arm_8k.png`（AO 通道填白）。")
    lines.append("")
    lines.append("**Fab / Quixel：** 需要 Epic 账号登录且在本机不可无头下载，本轮**跳过**（未登录、未抓取）。")
    lines.append("**Poliigon：** 付费，不公开直链；使用用户已下载的 3 套 8K（5212 / 7856 / 7495）。")
    os.makedirs(os.path.dirname(REPO_DOC), exist_ok=True)
    with open(REPO_DOC, "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
