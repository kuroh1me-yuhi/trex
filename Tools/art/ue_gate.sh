#!/usr/bin/env bash
# Serialize UE editor / asset / build access between parallel sessions.
#
#   Tools/art/ue_gate.sh acquire <owner> [timeout_s]     # true mutex, one holder
#   Tools/art/ue_gate.sh release <owner>
#   Tools/art/ue_gate.sh status
#   Tools/art/ue_gate.sh run <owner> [timeout_s] -- <command...>
#
# One lock directory `build/.ue_gate/lock` is the mutex: mkdir of an existing
# path fails atomically, so only one owner can hold it at a time.
# `run` acquires, executes, and always releases (EXIT trap) — prefer it.
# A lock older than UE_GATE_STALE_S (default 900) is considered abandoned and
# is removed by the next acquire.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
GATE="$ROOT/build/.ue_gate"
LOCK="$GATE/lock"
STALE_S="${UE_GATE_STALE_S:-900}"
mkdir -p "$GATE"

lock_owner() { cat "$LOCK/owner" 2>/dev/null | head -1; }

lock_age() {
  local m
  m=$(stat -c %Y "$LOCK" 2>/dev/null) || m=0
  [ "$m" -eq 0 ] && { echo 999999; return; }
  echo $(( $(date +%s) - m ))
}

is_stale() {
  [ -d "$LOCK" ] || return 1
  [ "$(lock_age)" -gt "$STALE_S" ] && return 0
  return 1
}

acquire() {
  local owner="$1" timeout="${2:-900}" start age
  start=$(date +%s)
  while true; do
    if is_stale; then
      echo "[ue_gate] removing stale lock (held by $(lock_owner), age $(lock_age)s)"
      rm -rf "$LOCK"
    fi
    if mkdir "$LOCK" 2>/dev/null; then
      echo "$owner" > "$LOCK/owner"
      echo "$$" > "$LOCK/pid"
      echo "[ue_gate] acquired by $owner (pid $$)"
      return 0
    fi
    age=$(( $(date +%s) - start ))
    if [ "$age" -ge "$timeout" ]; then
      echo "[ue_gate] TIMEOUT ${timeout}s, held by: $(lock_owner) for $(lock_age)s"
      return 1
    fi
    echo "[ue_gate] waiting ${age}s... held by $(lock_owner) | editors=$(tasklist 2>/dev/null | grep -ci UnrealEditor)"
    sleep 3
  done
}

release() {
  local owner="$1"
  if [ "$(lock_owner)" = "$owner" ]; then
    rm -rf "$LOCK"
    echo "[ue_gate] released by $owner"
  else
    echo "[ue_gate] not holder (held by $(lock_owner))"
  fi
}

cmd="${1:-status}"
case "$cmd" in
  acquire) acquire "${2:?owner}" "${3:-900}" ;;
  release) release "${2:?owner}" ;;
  status)
    if [ -d "$LOCK" ]; then
      echo "[ue_gate] holder: $(lock_owner)  age: $(lock_age)s"
    else
      echo "[ue_gate] holder: (none)"
    fi
    echo "[ue_gate] UnrealEditor processes: $(tasklist 2>/dev/null | grep -ci 'UnrealEditor')"
    echo "[ue_gate] World.exe processes:      $(tasklist 2>/dev/null | grep -ci 'World.exe')"
    ;;
  run)
    owner="${2:?owner}"; shift 2
    tmo=900
    if [ "${1:-}" != "--" ]; then tmo="$1"; shift; fi
    [ "${1:-}" = "--" ] && shift
    acquire "$owner" "$tmo" || exit 1
    trap 'release "$owner" >/dev/null 2>&1' EXIT INT TERM
    "$@"
    rc=$?
    release "$owner"
    trap - EXIT INT TERM
    exit $rc
    ;;
  *) echo "usage: ue_gate.sh acquire|release|status|run <owner> [timeout] [-- cmd...]" >&2; exit 2 ;;
esac
