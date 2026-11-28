"""world - S34 HD material set table (shared by the 4K downscale and the UE import).

Sources live on G: only. Everything here is data: no UE imports.
"""

import os

HD_ROOT = "G:/ResourceLibrary/materials/hd"

# kind: polyhaven | poliigon | ambientcg
SETS = [
    # ---- terrain layers (M_Ground) ----
    {"role": "Grass", "folder": "forrest_ground_01", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/forrest_ground_01", "res": 8192, "flipNormal": False,
     "uvCm": 300.0, "note": "forest floor / grass ground"},
    {"role": "Pebble", "folder": "dry_river_pebbles", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/dry_river_pebbles", "res": 8192, "flipNormal": False,
     "uvCm": 350.0, "note": "dry river pebbles / gravel"},
    {"role": "Rock", "folder": "rocky_terrain_02", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/rocky_terrain_02", "res": 8192, "flipNormal": False,
     "uvCm": 600.0, "note": "rocky terrain"},
    {"role": "Sand", "folder": "sand_01", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/sand_01", "res": 8192, "flipNormal": False,
     "uvCm": 350.0, "note": "sand"},
    {"role": "Snow", "folder": "snow_02", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/snow_02", "res": 8192, "flipNormal": False,
     "uvCm": 700.0, "note": "snow"},
    # ---- machine / POI surfaces ----
    {"role": "Concrete", "folder": "Poliigon_ConcreteWallCladding_7856", "kind": "poliigon",
     "license": "Poliigon paid (user-purchased), project-local only",
     "author": "Poliigon", "source": "https://www.poliigon.com/texture/concrete-wall-cladding-texture/7856",
     "res": 8192, "flipNormal": True, "uvCm": 250.0,
     "note": "concrete wall cladding (sid 7856)"},
    {"role": "Plastic", "folder": "Poliigon_PlasticMoldDryBlast_7495", "kind": "poliigon",
     "license": "Poliigon paid (user-purchased), project-local only",
     "author": "Poliigon", "source": "https://www.poliigon.com/texture/plastic-mold-dry-blast-texture/7495",
     "res": 8192, "flipNormal": True, "uvCm": 120.0,
     "note": "dry-blast molded plastic (sid 7495)"},
    {"role": "Ceramic", "folder": "Poliigon_ClayCeramicGlossy_5212", "kind": "poliigon",
     "license": "Poliigon paid (user-purchased), project-local only",
     "author": "Poliigon", "source": "https://www.poliigon.com/texture/clay-ceramic-glossy-texture/5212",
     "res": 8192, "flipNormal": True, "uvCm": 150.0,
     "note": "glossy clay ceramic (sid 5212)"},
    {"role": "BrushedSteel", "folder": "acg_Metal009_8k", "kind": "ambientcg",
     "license": "CC0", "author": "ambientCG",
     "source": "https://ambientcg.com/view?id=Metal009", "res": 8192, "flipNormal": True,
     "uvCm": 200.0, "note": "brushed steel (ambientCG Metal009)"},
    {"role": "Rust", "folder": "rusty_metal_02", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/rusty_metal_02", "res": 8192, "flipNormal": False,
     "uvCm": 250.0, "note": "rusty metal"},
    {"role": "Asphalt", "folder": "asphalt_02", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/asphalt_02", "res": 8192, "flipNormal": False,
     "uvCm": 400.0, "note": "asphalt"},
    {"role": "Brick", "folder": "red_brick_03", "kind": "polyhaven",
     "license": "CC0", "author": "Poly Haven",
     "source": "https://polyhaven.com/a/red_brick_03", "res": 8192, "flipNormal": False,
     "uvCm": 250.0, "note": "red brick (POI)"},
]

# Downloaded but kept on G: as extra 8K sources (not imported this stage).
EXTRA_DOWNLOADED = [
    {"folder": "aerial_grass_rock", "source": "https://polyhaven.com/a/aerial_grass_rock",
     "license": "CC0", "note": "second grass/rock set"},
    {"folder": "rock_face_03", "source": "https://polyhaven.com/a/rock_face_03",
     "license": "CC0", "note": "second rock set"},
    {"folder": "metal_plate", "source": "https://polyhaven.com/a/metal_plate",
     "license": "CC0", "note": "metal plate set"},
    {"folder": "hdri_env_sky_4k", "source": "(user download, source unconfirmed)",
     "license": "unconfirmed - local use only, do not redistribute",
     "note": "4K equirect sky HDR"},
]

# Map file name per kind. Poly Haven 8K JPG derivatives are the import sources
# (nor_dx = DirectX normal, arm = AO/Rough/Metal packed).
PH_MAPS = {"color": "diff", "normal": "nor_dx", "orm": "arm"}
POLIIGON_MAPS = {"color": "_BaseColor.png", "normal": "_Normal.png", "orm": "_ORM.png"}


def source_paths(entry):
    """Return {"color":abs, "normal":abs, "orm":abs} for an 8K set (forward slashes)."""
    folder = entry["folder"]
    base = HD_ROOT + "/" + folder
    kind = entry["kind"]
    if kind == "polyhaven":
        out = {}
        for key, suffix in PH_MAPS.items():
            name = "%s_%s_8k.jpg" % (folder, suffix)
            root = base + "/" + name
            # the three .blend.zips extracted their diffuse/rough into textures/
            legacy = base + "/textures/" + name
            out[key] = root if os.path.exists(root) else (legacy if os.path.exists(legacy) else root)
        return out
    if kind == "poliigon":
        out = {}
        for key, suffix in POLIIGON_MAPS.items():
            out[key] = "%s/8K/%s%s" % (base, folder, suffix)
        return out
    if kind == "ambientcg":
        return acg_source_paths(base)
    raise ValueError("unknown kind " + kind)


def acg_source_paths(base):
    """ambientCG zip file names vary slightly; resolve by substring."""
    names = os.listdir(base) if os.path.isdir(base) else []

    def pick(*needles):
        for name in names:
            low = name.lower()
            if all(n.lower() in low for n in needles) and low.endswith((".jpg", ".png")):
                return base + "/" + name
        return ""

    return {
        "color": pick("color"),
        "normal": pick("normalgl"),
        "ao": pick("ambientocclusion"),
        "rough": pick("roughness"),
        "metal": pick("metalness"),
    }


def get(role):
    for entry in SETS:
        if entry["role"] == role:
            return entry
    raise KeyError(role)
