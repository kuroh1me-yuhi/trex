"""world - S42 create the project-owned boot map Content/Maps/L_Boot.umap.

The seeded world (S42) no longer ships a hand-made opening scene. The boot map is a
blank level with one PlayerStart at the origin; the factory, terrain and spawn tile
all come from the world seed at runtime (USimSubsystem::GetSpawnAnchorTile).

Run (headless editor, no cook):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=E:/gameset/Tools/maps/make_boot_map.py -unattended -nullrhi -nosplash \
      -DDC-ForceMemoryCache -stdout

What it does:
  1. Creates a blank level at /Game/Maps/L_Boot (or reopens it if it already exists).
  2. Removes every PlayerStart and places one PlayerStart_Boot at the origin tile
     (world 50, 50, 200 cm). It is only a fallback spawn for the boot session.
  3. Leaves WorldSettings/GameMode untouched: DefaultEngine.ini's
     GlobalDefaultGameMode=/Script/FactoryGame.FactoryGameMode is the project default.
  4. Saves the level. No other actors.
"""

import unreal

MAP_PATH = "/Game/Maps/L_Boot"
SPAWN_X = 50.0
SPAWN_Y = 50.0
SPAWN_Z = 200.0
PLAYER_START_LABEL = "PlayerStart_Boot"


def log(message):
    print("S42_BOOT_MAP " + str(message))


def fail(message):
    print("S42_BOOT_MAP_ERROR " + str(message))
    raise RuntimeError(message)


def get_editor_world():
    subsystem = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    if subsystem is not None:
        return subsystem.get_editor_world()
    return unreal.EditorLevelLibrary.get_editor_world()


def remove_player_starts(actor_subsystem):
    removed = 0
    for actor in actor_subsystem.get_all_level_actors():
        if isinstance(actor, unreal.PlayerStart):
            actor_subsystem.destroy_actor(actor)
            removed += 1
    return removed


def main():
    level_subsystem = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actor_subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    if level_subsystem is None or actor_subsystem is None:
        fail("LevelEditorSubsystem / EditorActorSubsystem unavailable")

    if unreal.EditorAssetLibrary.does_asset_exist(MAP_PATH):
        log("map exists, opening %s" % MAP_PATH)
        if not level_subsystem.load_level(MAP_PATH):
            fail("load_level failed for %s" % MAP_PATH)
        log("removed old PlayerStart actors: %d" % remove_player_starts(actor_subsystem))
    else:
        log("creating blank level %s" % MAP_PATH)
        if not level_subsystem.new_level(MAP_PATH):
            fail("new_level failed for %s" % MAP_PATH)

    world = get_editor_world()
    if world is None:
        fail("no editor world after level creation")
    log("editor world: %s" % world.get_path_name())

    start = actor_subsystem.spawn_actor_from_class(
        unreal.PlayerStart, unreal.Vector(SPAWN_X, SPAWN_Y, SPAWN_Z), unreal.Rotator(0.0, 0.0, 0.0))
    if start is None:
        fail("failed to spawn PlayerStart")
    start.set_actor_label(PLAYER_START_LABEL)
    log("PlayerStart at (%.0f,%.0f,%.0f)" % (SPAWN_X, SPAWN_Y, SPAWN_Z))

    if not level_subsystem.save_current_level():
        fail("save_current_level failed")
    log("saved %s" % MAP_PATH)


main()
