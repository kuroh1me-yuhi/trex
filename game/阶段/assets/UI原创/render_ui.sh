#!/usr/bin/env bash
# usage: render_ui.sh <name-without-ext>  -> renders src/<name>.html to ../<name>.png (1920x1080)
set -e
BASE="/e/gameset/game/阶段/assets/UI原创"
EDGE="/c/Program Files (x86)/Microsoft/EdgeCore/157.0.4341.60/msedge.exe"
name="$1"
timeout 120 "$EDGE" --headless=new --disable-gpu --hide-scrollbars --allow-file-access-from-files \
  --window-size=1920,1080 --virtual-time-budget=2000 \
  --screenshot="E:/gameset/game/阶段/assets/UI原创/${name}.png" \
  "file:///E:/gameset/game/阶段/assets/UI原创/src/${name}.html" >/dev/null 2>&1
ls -la "$BASE/${name}.png"
