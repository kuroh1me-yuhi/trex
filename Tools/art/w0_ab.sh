#!/bin/bash
# W0 Flat · 用 e3 里已经验证能跑通的截图驱动出 A/B 图（每次运行只跑一个档位）。
# 用法：bash Tools/art/w0_ab.sh <tag>
#   tag = grass_real | grass_flat | fx_real | fx_flat | perf_real | perf_flat | wind_flat
set -u
EXE="D:/ue/UE_5.8/Engine/Binaries/Win64/UnrealEditor.exe"
PROJ="E:/gameset/World.uproject"
ID="${1:?tag required}"
OUT="E:/gameset/build/w0"
RESX="${RESX:-1280}"
RESY="${RESY:-720}"

case "$ID" in
grass_real) P=realistic; CMD="world.e3.run grass 205 -732 35";;
grass_flat) P=flat;      CMD="world.e3.run grass 205 -732 35";;
fx_real)    P=realistic; CMD="world.e3.run fx2 88 -659 35";;
fx_flat)    P=flat;      CMD="world.e3.run fx2 88 -659 35";;
perf_real)  P=realistic; CMD="world.e3.run perf 88 -659 10";;
perf_flat)  P=flat;      CMD="world.e3.run perf 88 -659 10";;
wind_flat)  P=flat;      CMD="world.env.e2astudio wind 1";;
*) echo "unknown tag $ID"; exit 2;;
esac

timeout 210 "$EXE" "$PROJ" -game -RenderOffscreen -ForceRes -ResX="$RESX" -ResY="$RESY" \
	-nosplash -nosound -unattended -DDC-ForceMemoryCache \
	-ExecCmds="DisableAllScreenMessages, world.newgame 20261122, world.look preset $P, $CMD" \
	-log -abslog="$OUT/run_$ID.log" > /dev/null 2>&1
RC=$?
echo "RUN $ID rc=$RC"

# 把这一轮的产物按 tag 存好（e3 的文件名会互相覆盖）
case "$ID" in
grass_real|grass_flat)
	for f in ground_grass_2m ground_grass_30m ground_grass_wide; do
		[ -f "E:/gameset/build/e3/$f.png" ] && cp -f "E:/gameset/build/e3/$f.png" "$OUT/${ID}_$f.png"
	done;;
fx_real|fx_flat)
	for f in fog_off_noon lut_off lut_on shadows_150m shadows_ground; do
		[ -f "E:/gameset/build/e3/$f.png" ] && cp -f "E:/gameset/build/e3/$f.png" "$OUT/${ID}_$f.png"
	done;;
wind_flat)
	for f in wind_a wind_b; do
		[ -f "E:/gameset/build/e2a/$f.png" ] && cp -f "E:/gameset/build/e2a/$f.png" "$OUT/flat_$f.png"
	done;;
esac
ls -la "$OUT" | grep -c png
