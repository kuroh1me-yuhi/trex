"""world - S31 audio source preparation (CC0 only).

Downloads the S31 CC0 sources (Freesound CC0 previews) and decodes the local
Kenney packs, then writes ready-to-import 48 kHz PCM16 WAVs under
ArtStaging/Audio/S31 plus a per-file manifest (source URL, author, licence,
duration, SHA256).

Why previews for Freesound: downloading the original file needs an OAuth token.
Freesound publishes a high-quality (HQ) MP3 preview of every sound; for CC0
samples that preview is the same recording and carries the same CC0 licence.
The preview is decoded with libsndfile and re-encoded as PCM16 WAV because the
UE 5.8 sound importer takes WAV/OGG (not MP3).

Run with the bundled Python:
  python Tools/audio/prepare_s31_audio.py

Output:
  ArtStaging/Audio/S31/<Name>.wav
  ArtStaging/Audio/S31/manifest.json
"""

import hashlib
import json
import os
import urllib.request

import numpy as np
import soundfile as sf

PROJECT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT_DIR = os.path.join(PROJECT, "ArtStaging", "Audio", "S31")
CACHE_DIR = r"G:\ResourceLibrary\audio\s31_sources"
KENNEY_SCI = r"G:\ResourceLibrary\audio\kenney_sci-fi_sounds\Audio"
KENNEY_UI = r"G:\ResourceLibrary\audio\kenney_interface_sounds\Audio"
TARGET_SR = 48000
PEAK = 0.707  # -3 dBFS headroom, the submix limiter catches the rest.

# kind: "freesound" (HQ preview download) or "kenney" (local ogg)
SOURCES = [
    # --- ambience: one seamless loop per land biome -----------------------
    dict(name="S_Ambient_Forest", kind="freesound", folder="Ambience",
         source_id="637559", author="kyles",
         title="forest ambience constant breeze.flac",
         page="https://freesound.org/people/kyles/sounds/637559/",
         preview="https://cdn.freesound.org/previews/637/637559_612689-hq.mp3",
         loop=True, channels=2, maxSeconds=40),
    dict(name="S_Ambient_Plains", kind="freesound", folder="Ambience",
         source_id="139337", author="felix.blume",
         title="Wind blowing in the grass of a patagonian plain (Tierra del Fuego)",
         page="https://freesound.org/people/felix.blume/sounds/139337/",
         preview="https://cdn.freesound.org/previews/139/139337_1661766-hq.mp3",
         loop=True, channels=2, maxSeconds=40),
    dict(name="S_Ambient_Desert", kind="freesound", folder="Ambience",
         source_id="454361", author="kyles",
         title="wind light desert day steady eerie with crickets.flac",
         page="https://freesound.org/people/kyles/sounds/454361/",
         preview="https://cdn.freesound.org/previews/454/454361_612689-hq.mp3",
         loop=True, channels=2, maxSeconds=40),
    # --- machine hum: 3 layers -------------------------------------------
    dict(name="S_Machine_Low", kind="kenney", folder="Machines",
         local="spaceEngineLow_000.ogg", loop=True, channels=1, fadeSeconds=0.25),
    dict(name="S_Machine_Mid", kind="kenney", folder="Machines",
         local="engineCircular_001.ogg", loop=True, channels=1, fadeSeconds=0.25),
    dict(name="S_Machine_High", kind="kenney", folder="Machines",
         local="computerNoise_001.ogg", loop=True, channels=1, fadeSeconds=0.25),
    # --- UI: click / build / research / error ----------------------------
    dict(name="S_UI_Click", kind="kenney", folder="UI", pack="ui",
         local="click_001.ogg", loop=False, channels=1),
    dict(name="S_UI_Build", kind="kenney", folder="UI", pack="ui",
         local="drop_001.ogg", loop=False, channels=1),
    dict(name="S_UI_Research", kind="kenney", folder="UI", pack="ui",
         local="confirmation_002.ogg", loop=False, channels=1),
    dict(name="S_UI_Error", kind="kenney", folder="UI", pack="ui",
         local="error_004.ogg", loop=False, channels=1),
    # --- pipe flow --------------------------------------------------------
    dict(name="S_Pipe_Flow", kind="freesound", folder="Pipes",
         source_id="700254", author="JackRabbott",
         title="Water Pipe Flow 210914-006.wav",
         page="https://freesound.org/people/JackRabbott/sounds/700254/",
         preview="https://cdn.freesound.org/previews/700/700254_13362003-hq.mp3",
         loop=True, channels=1, maxSeconds=40),
]

FS_LICENSE = "CC0 1.0 (public domain dedication)"
KENNEY_LICENSE = "CC0 1.0"


def log(msg):
    print("S31AUDIO " + msg)


def download(url, path):
    if os.path.exists(path) and os.path.getsize(path) > 1024:
        return
    req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(req, timeout=90) as resp, open(path, "wb") as out:
        out.write(resp.read())


def preview_url(source):
    # The HQ preview URL is pinned in SOURCES: the CDN filename embeds a user id
    # that is not derivable from the sound id, and the pinned URL lets a rerun
    # work entirely offline from the cached preview in G:\ResourceLibrary\audio.
    direct = source.get("preview")
    if direct:
        return direct
    page = source["page"]
    req = urllib.request.Request(page, headers={"User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        html = resp.read().decode("utf-8", "replace")
    import re
    match = re.search(r"cdn\.freesound\.org/previews/\d+/\d+_\d+-hq\.mp3", html)
    if not match:
        match = re.search(r"cdn\.freesound\.org/previews/\d+/\d+_\d+-lq\.mp3", html)
    if not match:
        raise RuntimeError("no preview in " + page)
    return "https://" + match.group(0)


def to_stereo(data, channels):
    if data.ndim == 1:
        data = data[:, None]
    if channels == 1 and data.shape[1] > 1:
        data = data.mean(axis=1, keepdims=True)
    if channels == 2 and data.shape[1] == 1:
        data = np.repeat(data, 2, axis=1)
    return data


def loop_crossfade(data, sr, fade_seconds=1.5):
    """Fold the tail into the head so a looping component has no click."""
    n = data.shape[0]
    fade = int(sr * fade_seconds)
    if n <= fade * 2:
        return data
    t = np.linspace(0.0, 1.0, fade, endpoint=False)[:, None]
    w_out = np.cos(t * np.pi / 2.0) ** 2
    w_in = np.sin(t * np.pi / 2.0) ** 2
    head = data[:fade] * w_in + data[n - fade:] * w_out
    return np.concatenate([head, data[fade:n - fade]], axis=0)


def edge_fade(data, sr, seconds=0.004):
    """Force the first/last samples to 0 so the UE importer sees a clean loop."""
    fade = min(int(sr * seconds), data.shape[0] // 2)
    if fade <= 1:
        return data
    ramp = np.linspace(0.0, 1.0, fade, endpoint=True)[:, None]
    data[:fade] *= ramp
    data[-fade:] *= ramp[::-1]
    return data


def normalize(data):
    peak = float(np.max(np.abs(data))) if data.size else 0.0
    if peak > 1e-6:
        data = data * (PEAK / peak)
    return np.clip(data, -1.0, 1.0)


def process(source):
    os.makedirs(OUT_DIR, exist_ok=True)
    out_path = os.path.join(OUT_DIR, source["name"] + ".wav")
    entry = dict(source)
    entry.pop("kind", None)

    if source["kind"] == "freesound":
        os.makedirs(CACHE_DIR, exist_ok=True)
        url = preview_url(source)
        cache = os.path.join(CACHE_DIR, source["source_id"] + os.path.splitext(url)[1])
        download(url, cache)
        data, sr = sf.read(cache, always_2d=True, dtype="float64")
        entry["license"] = FS_LICENSE
        entry["downloadUrl"] = url
    else:
        pack = source.get("pack", "sci-fi")
        if pack == "ui":
            local = os.path.join(KENNEY_UI, source["local"])
            page = "https://kenney.nl/assets/interface-sounds"
        else:
            local = os.path.join(KENNEY_SCI, source["local"])
            page = "https://kenney.nl/assets/sci-fi-sounds"
        entry["page"] = page
        entry["license"] = KENNEY_LICENSE
        entry["author"] = "Kenney"
        entry["title"] = source["local"]
        entry["downloadUrl"] = page
        data, sr = sf.read(local, always_2d=True, dtype="float64")

    data = to_stereo(data, source["channels"])
    # Keep ambience/pipe beds short: 40 s is plenty for a seamless loop and
    # keeps the imported uassets (and the LFS repo) small.
    max_seconds = source.get("maxSeconds")
    if max_seconds:
        data = data[:int(sr * max_seconds)]
    raw_duration = data.shape[0] / float(sr)

    # Linear resample to 48 kHz (sources are 44.1/48 kHz; libsndfile has no
    # resampler, and a linear kernel is fine for noise/ambience beds).
    if sr != TARGET_SR:
        n_out = int(round(data.shape[0] * TARGET_SR / float(sr)))
        x_old = np.linspace(0.0, 1.0, data.shape[0], endpoint=False)
        x_new = np.linspace(0.0, 1.0, n_out, endpoint=False)
        data = np.stack([np.interp(x_new, x_old, data[:, c]) for c in range(data.shape[1])], axis=1)
        sr = TARGET_SR

    if source["loop"]:
        data = loop_crossfade(data, sr, float(source.get("fadeSeconds", 1.5)))
    # Remove DC offset (libsndfile/OGG sources can carry a small bias; the UE
    # importer flags it as a loop-pop risk).
    data = data - np.mean(data, axis=0, keepdims=True)
    data = normalize(data)
    if source["loop"]:
        data = edge_fade(data, sr)
    sf.write(out_path, data, sr, subtype="PCM_16")

    digest = hashlib.sha256(open(out_path, "rb").read()).hexdigest()
    entry.update(dict(
        wav=os.path.relpath(out_path, PROJECT).replace("\\", "/"),
        sampleRate=sr,
        channels=int(data.shape[1]),
        durationSeconds=round(data.shape[0] / float(sr), 3),
        sourceDurationSeconds=round(raw_duration, 3),
        bytes=os.path.getsize(out_path),
        sha256=digest,
    ))
    log("%-18s %6.2fs %dch %s" % (source["name"], entry["durationSeconds"],
                                   entry["channels"], entry["license"]))
    return entry


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    manifest = {"stage": "S31", "note": "All sources CC0. WAVs are 48 kHz PCM16 ready for UE import.",
                "files": []}
    for source in SOURCES:
        manifest["files"].append(process(source))
    with open(os.path.join(OUT_DIR, "manifest.json"), "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)
    log("PREPARE_OK files=%d out=%s" % (len(manifest["files"]), OUT_DIR))


if __name__ == "__main__":
    main()

