import json, os
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
rows = json.load(open(os.path.join(OUT,"islands_table.json"), encoding="utf-8"))
print("total islands", len(rows), "verts", sum(r["v"] for r in rows))
# how the 541 islands distribute over color class by brightness
buckets = {"very_light":0,"light":0,"mid":0,"dark":0}
for r in rows:
    v = r["val"]
    if v>0.8: buckets["very_light"] += r["v"]
    elif v>0.62: buckets["light"] += r["v"]
    elif v>0.36: buckets["mid"] += r["v"]
    else: buckets["dark"] += r["v"]
print(json.dumps(buckets, ensure_ascii=False))
print("z range", min(r["z"][0] for r in rows), max(r["z"][1] for r in rows))
