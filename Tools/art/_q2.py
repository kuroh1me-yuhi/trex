import json
d=json.load(open(r"E:\gameset\Art\TripoAssets\S39\parts\s39j_measure.json",encoding="utf-8"))
print("GROUPS", list(d.keys()))
for g in ("face","glove","arm_skin","skirt"):
    print("==",g,"bb",d[g]["bbox"])
    for i in d[g]["islands"]:
        print("  isl%-2d n=%-4d bb=%s c=%s len=%.2f a=%s b=%s"%(i["i"],i["n"],i["bb"],i["c"],i["pca"]["len"],i["pca"]["a"],i["pca"]["b"]))
