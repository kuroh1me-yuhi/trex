#!/bin/bash
# W5 · 同机位 before/after 截图（一次运行只出一张图）。
# 用法：bash Tools/art/w5_shots.sh <before|after|collision|grass> [name]
set -u
EDITOR="D:/ue/UE_5.8/Engine/Binaries/Win64/UnrealEditor.exe"
PKG="E:/gameset/dist/Windows/World/Binaries/Win64/World.exe"
PROJ="E:/gameset/World.uproject"
ID="${1:-after}"
NAME="${2:-w5_style_${ID}}"
TIMEOUT="${3:-300}"

# 246,-732 是「斜坡 + 草 + 树 + 天空」都在画面里的机位（pkg_c2fix.png 那一带）。
# 参数：<tileX> <tileY> <Name> [DeltaZ] [Pitch] [Yaw] [Delay] [AutoQuit] [TilesPerSide] [WaterZ]
SHOT="world.s24shot 246 -732 ${NAME} 25 -16 35 9 1 0 0"

case "$ID" in
before)
	# 打包版（W4 的旧二进制 + 旧 LUT + 旧 PP_Flat）= 真正的「改前」
	EXE="$PKG"; CMD="world.newgame 20261122, $SHOT"; LOG="build/w5/shot_before.log"
	;;
after)
	# 新编辑器二进制 + 新 LUT / PP_Flat = 「改后」
	EXE="$EDITOR"; CMD="world.newgame 20261122, $SHOT"; LOG="build/w5/shot_after.log"
	;;
collision)
	EXE="$EDITOR"
	CMD="world.newgame 20261122, world.veg.collision, world.veg.stats, world.quitdelay 10"
	LOG="build/w5/shot_collision.log"
	;;
grass)
	EXE="$EDITOR"
	# 地形编辑后重建：先挖一块地，再看草是不是跟着地面走
	CMD="world.newgame 20261122, world.selfcheck, world.quitdelay 20"
	LOG="build/w5/shot_selfcheck.log"
	;;
*)
	echo "unknown run id '$ID'"; exit 2;;
esac

echo "RUN $ID exe=$EXE"
timeout "$TIMEOUT" "$EXE" "$PROJ" -game -RenderOffscreen -ForceRes -ResX=1600 -ResY=900 \
	-nosplash -nosound -unattended -DDC-ForceMemoryCache \
	-ExecCmds="DisableAllScreenMessages, $CMD" -log -abslog="E:/gameset/$LOG" > /dev/null 2>&1
echo "RUN_RC=$ID:$?"
for p in $(tasklist 2>/dev/null | grep -i "UnrealEditor\|World.exe" | awk '{print $2}'); do
	taskkill /F /PID $p > /dev/null 2>&1 && echo "killed leftover $p"
done
