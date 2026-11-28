# -*- coding: utf-8 -*-
import io
import json
import sys

P = r"E:\gameset\Art\TripoAssets\S39\parts\part_manifest.json"
m = json.load(io.open(P, encoding="utf-8"))
print("GROUPS", m["group_count"], "TRIS", m["source_tris"], m["parts_tris"], "DROP", m["dropped_tris"])
for g in m["groups"]:
    print("%-22s isl=%-4d tris=%d" % (g["name"], g["island_count"], g["tris"]))

want = sys.argv[1] if len(sys.argv) > 1 else None
zmax = float(sys.argv[2]) if len(sys.argv) > 2 else 999
if want:
    print("--- detail", want, "z<", zmax, "---")
    for g in m["groups"]:
        if g["name"] != want:
            continue
        for i in g["islands"]:
            if i["ctr"][2] < zmax:
                print(i["isl"], i["faces"], [round(v, 3) for v in i["ctr"]],
                      [round(v, 3) for v in i["dim"]], i["how"][:40])
