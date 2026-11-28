#!/bin/bash
# 跑一次 headless 编辑器脚本，然后确保进程真的退出（UE 的 quit 命令有时不生效）。
# 用法：bash Tools/art/run_ue_py.sh <脚本名> <日志名> [超时秒]
set -u
SCRIPT="$1"
LOG="$2"
TIMEOUT="${3:-300}"
EXE="D:/ue/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
PROJ="E:/gameset/World.uproject"

# 先清干净：上一次没退的编辑器每个占 ~4 GB，堆三个就 OOM。
for p in $(tasklist 2>/dev/null | grep -i "UnrealEditor-Cmd" | awk '{print $2}'); do
	taskkill /F /PID "$p" > /dev/null 2>&1
done

timeout "$TIMEOUT" "$EXE" "$PROJ" \
	-ExecCmds="py exec(open(r'E:/gameset/Tools/art/$SCRIPT').read()); quit" \
	-unattended -nosplash -nosound -stdout -FullStdOutLogOutput \
	-abslog="E:/gameset/build/w0/$LOG" > /dev/null 2>&1
RC=$?
echo "UE_RUN_RC=$RC"

for p in $(tasklist 2>/dev/null | grep -i "UnrealEditor-Cmd" | awk '{print $2}'); do
	taskkill /F /PID "$p" > /dev/null 2>&1 && echo "killed leftover $p"
done
