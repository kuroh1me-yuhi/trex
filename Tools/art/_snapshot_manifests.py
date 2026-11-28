"""E2a: take a STABLE snapshot of the staging manifests.

The S48/S47 staging sessions are still writing ArtStaging, and manifest.json is
rewritten whole (a read during the rewrite can miss categories entirely - the first
E2a import run lost ground/cliff that way). So: poll until the file has been byte
identical for `STABLE_S` seconds AND contains every item E2a needs, then freeze a copy
under build/e2a/. The import script merges this snapshot as a fallback index and
records, per asset, whether its sha256 came from the live manifest or the snapshot.

Run with the DSH bundled python (plain file IO, no engine needed):
  python Tools/art/_snapshot_manifests.py [--wait 240]
"""
import argparse
import hashlib
import json
import os
import shutil
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT_DIR = os.path.join(ROOT, "build", "e2a")

NEEDED_S48 = [
    "ground_dirt_path_01", "ground_grass_worn_01", "ground_gravel_01",
    "ground_leaf_litter_01", "ground_mud_wet_01", "snow_trampled_01",
    "cliff_face_temperate", "cliff_strata_rock06", "cliff_strata_sedimentary",
    "bark_brown_02", "leaf_single_01",
    "water_foam_01", "water_puddle_wet_01", "water_shore_transition_01",
    "T_CloudShape_1024", "T_CloudDetail_512", "T_CloudCurl_512",
    "T_WaterNormal_01_1024", "T_WaterNormal_02_1024", "T_WaterFoam_512",
    "LUT_TealOrange", "LUT_Neutral",
    "hdri_morning_01", "hdri_noon_01", "hdri_overcast_01", "hdri_moonlit_01",
    "hdri_starry_01",
]
NEEDED_S47 = ["baked_grass_gm01_tall", "baked_grass_gm01_mid", "baked_grass_gm01_large",
              "baked_grass_gm02_e", "baked_fern_02_b", "baked_celandine_01_c",
              "baked_shrub_01_a", "shrub_03", "shrub_04", "tree_stump_01"]


def read_doc(path):
    try:
        with open(path, "r", encoding="utf-8") as handle:
            return json.load(handle)
    except Exception as exc:  # noqa: BLE001
        return {"__error__": repr(exc)}


def ids_of(doc):
    out = set()
    for item in doc.get("items") or []:
        out.add(item.get("id"))
    for asset in doc.get("assets") or []:
        out.add(asset.get("id"))
    return out


def digest(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()


def snapshot(label, path, needed, wait_s, seen):
    deadline = time.time() + wait_s
    last_digest = None
    last_change = time.time()
    while time.time() < deadline:
        if not os.path.isfile(path):
            time.sleep(5)
            continue
        current = digest(path)
        if current != last_digest:
            last_digest = current
            last_change = time.time()
        stable_for = time.time() - last_change
        doc = read_doc(path)
        have = ids_of(doc)
        missing = [x for x in needed if x not in have]
        if stable_for >= 20 and not missing:
            target = os.path.join(OUT_DIR, "manifest_%s_snapshot.json" % label)
            shutil.copyfile(path, target)
            meta = {"label": label, "source": path, "snapshot": target,
                    "sha256": current, "bytes": os.path.getsize(path),
                    "taken_at": time.strftime("%Y-%m-%d %H:%M:%S"),
                    "items": len(doc.get("items") or []),
                    "assets": len(doc.get("assets") or []),
                    "stable_s": round(stable_for, 1)}
            with open(os.path.join(OUT_DIR, "manifest_%s_snapshot.meta.json" % label), "w",
                      encoding="utf-8") as handle:
                json.dump(meta, handle, indent=1, ensure_ascii=False)
            print("[%s] STABLE after %.0fs  items=%d assets=%d -> %s"
                  % (label, stable_for, meta["items"], meta["assets"], target))
            return meta, missing
        seen.append((label, round(stable_for), len(missing), missing[:4]))
        print("[%s] waiting: stable_for=%.0fs missing=%d %s"
              % (label, stable_for, len(missing), missing[:4]))
        time.sleep(8)
    print("[%s] TIMEOUT - no stable complete manifest within %ss" % (label, wait_s))
    return None, [x for x in needed]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--wait", type=int, default=300)
    args = parser.parse_args()
    os.makedirs(OUT_DIR, exist_ok=True)
    seen = []
    m48, miss48 = snapshot("s48", os.path.join(ROOT, "ArtStaging", "S48_Materials", "manifest.json"),
                           NEEDED_S48, args.wait, seen)
    m47, miss47 = snapshot("s47", os.path.join(ROOT, "ArtStaging", "S47_Vegetation", "manifest.json"),
                           NEEDED_S47, max(60, args.wait // 3), seen)
    summary = {"s48": m48, "s47": m47, "missing_s48": miss48, "missing_s47": miss47}
    with open(os.path.join(OUT_DIR, "manifest_snapshot_summary.json"), "w", encoding="utf-8") as handle:
        json.dump(summary, handle, indent=1, ensure_ascii=False)
    print(json.dumps({"s48_ok": bool(m48), "s47_ok": bool(m47),
                      "missing_s48": miss48, "missing_s47": miss47}, ensure_ascii=False))


main()
