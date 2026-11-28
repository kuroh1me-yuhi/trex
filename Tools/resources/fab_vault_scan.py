"""扫描 Epic/Fab 本地库：找出已下载的 Fab / Quixel Megascans 资产。

用途：用户在 Epic Games Launcher 的 Fab 页签里「Add to library / Download」之后，
文件会落到 VaultCache（引擎资产包）或 Quixel Bridge 库（原始贴图/网格）；
本脚本把它们列出来，交给 import_env_* 入库。

用法：
  python Tools/resources/fab_vault_scan.py            # 扫描 + 写 build/fab/vault.json
"""

from __future__ import annotations

import json
import os
from pathlib import Path

VAULT = Path(r"C:/ProgramData/Epic/EpicGamesLauncher/VaultCache")
MANIFESTS = Path(r"C:/ProgramData/Epic/EpicGamesLauncher/Data/Manifests")
BRIDGE_LIBS = [Path(r"G:/ResourceLibrary"), Path(r"D:/MegascansLibrary"),
               Path.home() / "Documents" / "MegascansLibrary"]
OUT = Path("build/fab")


def scan_vault() -> list[dict]:
    rows: list[dict] = []
    if not VAULT.is_dir():
        return rows
    for item in VAULT.rglob("*.item"):
        try:
            data = json.loads(item.read_text(encoding="utf-8", errors="replace"))
        except Exception:  # noqa: BLE001
            continue
        rows.append(
            {
                "source": "vault",
                "app": data.get("AppName"),
                "display": data.get("DisplayName"),
                "version": data.get("CompleteVersion"),
                "install": data.get("InstallLocation"),
                "manifest": str(item),
                "bytes": item.stat().st_size,
            }
        )
    return rows


def scan_fab_library() -> list[dict]:
    """VaultCache/FabLibrary 下的 listings 数据库与已展开目录。"""
    rows: list[dict] = []
    lib = VAULT / "FabLibrary"
    if not lib.is_dir():
        return rows
    for entry in lib.iterdir():
        size = entry.stat().st_size if entry.is_file() else 0
        rows.append({"source": "fab-library", "path": str(entry), "bytes": size,
                     "is_dir": entry.is_dir()})
    return rows


def scan_bridge_libs() -> list[dict]:
    rows: list[dict] = []
    for lib in BRIDGE_LIBS:
        if not lib.is_dir():
            continue
        for root, dirs, files in os.walk(lib):
            depth = root[len(str(lib)):].count(os.sep)
            if depth > 2:
                dirs[:] = []
                continue
            rel = os.path.relpath(root, lib)
            rows.append({"source": "bridge", "root": str(lib), "subdir": rel,
                         "files": len(files)})
    return rows


def scan_manifests() -> list[dict]:
    rows: list[dict] = []
    if not MANIFESTS.is_dir():
        return rows
    for item in MANIFESTS.glob("*.item"):
        try:
            data = json.loads(item.read_text(encoding="utf-8", errors="replace"))
        except Exception:  # noqa: BLE001
            continue
        rows.append({"source": "manifest", "app": data.get("AppName"),
                     "display": data.get("DisplayName"),
                     "install": data.get("InstallLocation")})
    return rows


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    report = {
        "vault_root": str(VAULT),
        "vault_entries": scan_vault(),
        "fab_library": scan_fab_library(),
        "bridge_libraries": scan_bridge_libs(),
        "installed_apps": scan_manifests(),
    }
    (OUT / "vault.json").write_text(json.dumps(report, ensure_ascii=False, indent=2),
                                    encoding="utf-8")
    print("vault:", str(VAULT), "exists=", VAULT.is_dir())
    print("vault entries:", len(report["vault_entries"]))
    print("fab library entries:", len(report["fab_library"]))
    print("bridge libraries:", len(report["bridge_libraries"]))
    print("installed apps:", [r.get("display") for r in report["installed_apps"]])
    print("written:", OUT / "vault.json")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
