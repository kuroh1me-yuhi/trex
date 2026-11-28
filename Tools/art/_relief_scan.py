"""Pick high-relief tiles for screenshots (headless, no rendering)."""
import json

import unreal  # noqa: F401  (ensures the module is importable in commandlet context)

# TerrainGenerator is C++; expose via the console command world.terrainprobe if present.
# Fallback: use the existing console command through unreal.SystemLibrary? Simpler: call the
# command line tool implemented in FactoryConsoleCommands if it exists.
try:
    unreal.SystemLibrary.execute_console_command(None, "world.reliefscan")
    print("RELIEFSCAN dispatched")
except Exception as exc:  # noqa: BLE001
    print("RELIEFSCAN failed", exc)
