#!/bin/bash
# W0 Flat · 逐个跑 game 模式并截图（一次运行只出一张图：vshotat 的相机会立刻瞬移）。
# 用法：bash Tools/art/w0_shots.sh <run_id>
set -u
EXE="D:/ue/UE_5.8/Engine/Binaries/Win64/UnrealEditor.exe"
PROJ="E:/gameset/World.uproject"
ID="${1:-}"
TIMEOUT="${2:-240}"

case "$ID" in
sweep)
	# 工厂斜前方固定机位，同一次运行里先 realistic 后 flat（looksweep 内部用 timer，安全）
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.looksweep preset realistic:flat 7 6"
	;;
grass_real|grass_flat)
	P=$([ "$ID" = "grass_real" ] && echo realistic || echo flat)
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.look preset $P, world.vshotat 205 -732 w0_${ID} 25 -28 35 9 1 0 0"
	;;
water_real|water_flat)
	P=$([ "$ID" = "water_real" ] && echo realistic || echo flat)
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.look preset $P, world.vshotat 856 -3072 w0_${ID} 90 -18 20 9 1 0 0 0.0"
	;;
perf_real|perf_flat)
	P=$([ "$ID" = "perf_real" ] && echo realistic || echo flat)
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.look preset $P, world.e3.run perf 88 -659 10"
	;;
selfcheck)
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.selfcheck"
	;;
wind_flat)
	# Flat 档下两张同一机位、0.5 s 间隔的图（只有 WPO 会在两帧之间动）
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.look preset flat, world.env.e2astudio wind 1"
	;;
e9wind_flat)
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.look preset flat, world.e9wind, world.quitdelay 12"
	;;
forest_find)
	CMDS="DisableAllScreenMessages, world.newgame 20261122, world.findarchetype forest 6 3"
	;;
*)
	echo "unknown run id '$ID'"; exit 2;;
esac

timeout "$TIMEOUT" "$EXE" "$PROJ" -game -RenderOffscreen -ForceRes -ResX=${RESX:-1280} -ResY=${RESY:-720} \
	-nosplash -nosound -unattended -DDC-ForceMemoryCache \
	-ExecCmds="$CMDS" -log -abslog="E:/gameset/build/w0/run_$ID.log" > /dev/null 2>&1
echo "RUN_RC=$ID:$?"
for p in $(tasklist 2>/dev/null | grep -i "UnrealEditor" | awk '{print $2}'); do
	taskkill /F /PID $p > /dev/null 2>&1 && echo "killed leftover $p"
done
