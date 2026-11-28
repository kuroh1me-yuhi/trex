"""world - S31 audio import (UE 5.8 headless python).

Imports the 11 prepared CC0 WAVs from ArtStaging/Audio/S31 into:
  /Game/Audio/Ambience  S_Ambient_{Forest,Plains,Desert}   (looping, stereo)
  /Game/Audio/Machines  S_Machine_{Low,Mid,High}           (looping, mono)
  /Game/Audio/UI        S_UI_{Click,Build,Research,Error}  (one-shots)
  /Game/Audio/Pipes     S_Pipe_Flow                        (looping, mono)

Looping is enabled on the looping beds so a bare USoundWave plays forever; the
runtime subsystem still drives fading/layering with UAudioComponent.
Sound classes/submixes are created at runtime by UFactoryAudioSubsystem, not
baked here (they also have to be built on a cooked client).

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=Tools/audio/import_s31_audio.py -unattended -nosplash -nullrhi -stdout
Writes ArtStaging/Audio/S31/import_summary.json.
"""

import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
STAGING = PROJECT_DIR + "/ArtStaging/Audio/S31"
SUMMARY = STAGING + "/import_summary.json"

ASSETS = [
    # name, folder, looping
    ("S_Ambient_Forest", "Ambience", True),
    ("S_Ambient_Plains", "Ambience", True),
    ("S_Ambient_Desert", "Ambience", True),
    ("S_Machine_Low", "Machines", True),
    ("S_Machine_Mid", "Machines", True),
    ("S_Machine_High", "Machines", True),
    ("S_UI_Click", "UI", False),
    ("S_UI_Build", "UI", False),
    ("S_UI_Research", "UI", False),
    ("S_UI_Error", "UI", False),
    ("S_Pipe_Flow", "Pipes", True),
]

REPORT = {"imported": [], "failed": [], "loopingSet": [], "loopingFailed": []}


def log(message):
    print("S31 " + message)


def set_looping(wave, expected):
    """bLooping is a bitfield; UE python exposes it without the b prefix."""
    for prop in ("looping", "b_looping", "bLooping"):
        try:
            wave.set_editor_property(prop, bool(expected))
            if bool(wave.get_editor_property(prop)) == bool(expected):
                REPORT["loopingSet"].append(wave.get_name() + ":" + prop)
                return True
        except Exception:
            continue
    REPORT["loopingFailed"].append(wave.get_name())
    return False


def import_one(name, folder, looping):
    src = STAGING + "/" + name + ".wav"
    dest = "/Game/Audio/" + folder
    task = unreal.AssetImportTask()
    task.filename = src
    task.destination_path = dest
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = False
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])

    wave = unreal.load_asset(dest + "/" + name)
    if wave is None:
        REPORT["failed"].append(name + ":no-asset")
        log("FAIL " + name)
        return

    set_looping(wave, looping)
    try:
        wave.set_editor_property("sound_group", unreal.SoundGroup.SOUNDGROUP_WEAPONS)
    except Exception:
        pass
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(wave)
    except Exception as exc:  # noqa: BLE001
        REPORT["failed"].append(name + ":save " + repr(exc))
        return

    duration = float(wave.get_editor_property("duration"))
    REPORT["imported"].append({
        "name": name,
        "asset": wave.get_path_name(),
        "duration": round(duration, 3),
        "looping": looping,
    })
    log("OK %-18s %5.2fs %s" % (name, duration, wave.get_path_name()))


def main():
    for folder in ("Ambience", "Machines", "UI", "Pipes"):
        path = "/Game/Audio/" + folder
        if not unreal.EditorAssetLibrary.does_directory_exist(path):
            unreal.EditorAssetLibrary.make_directory(path)
    for name, folder, looping in ASSETS:
        import_one(name, folder, looping)

    REPORT["ok"] = not REPORT["failed"]
    os.makedirs(STAGING, exist_ok=True)
    with open(SUMMARY, "w", encoding="utf-8") as handle:
        json.dump(REPORT, handle, indent=2, ensure_ascii=False)
    if REPORT["ok"]:
        log("IMPORT_OK assets=%d looping=%d" % (len(REPORT["imported"]),
                                                len(REPORT["loopingSet"])))
    else:
        log("IMPORT_FAIL %s" % "; ".join(REPORT["failed"]))
    unreal.SystemLibrary.quit_editor()


main()
