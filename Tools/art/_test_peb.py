import unreal, json
out={}
for path in ['/Game/PebblesStonePack/Materials/M_Pebbles.M_Pebbles',
             '/Game/PebblesStonePack/Textures/T_Grass_4K_Albedo.T_Grass_4K_Albedo']:
    a=unreal.load_asset(path)
    out[path]= bool(a)
print('PEB '+json.dumps(out))
