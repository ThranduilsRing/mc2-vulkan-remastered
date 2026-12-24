<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a sound

This sample replaces one stock sound and adds a new one from a mod folder. The example mod `howto-sound` swaps the main-menu music loop `music27` for a two-note tone, and adds a three-note chime, `howto_chime`, that the Howto Ridge mission plays as it starts. Every streamed sound in the game (`data/sound/*.wav`: music, briefings, mission speech) is opened through the mod layers, so the same steps work for any of them.

There is no picture for this page: the result is heard, and the log lines under "Check it worked" show it.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3, installed |
| Example mods built first | `howto-weapons`, `howto-werewolf` and `howto-campaign` from [add-a-weapon.md](add-a-weapon.md), [add-a-mech.md](add-a-mech.md) and [add-a-mission.md](add-a-mission.md), in `mods/` in the game folder. The example edits the `howto-campaign` mission script |
| Python | 3.14 or newer (`py -3 --version`). The script writes its own audio with the standard `wave` module; nothing is copied from the game |
| Where to run | A Command Prompt in the `modkit` folder (see "Before you start" in the [index](README.md)). `..` is then your game folder. From a source checkout, write your game folder in place of `..` |

## Concepts

- **Streamed sound by name.** A mod file `data/sound/<name>.wav` replaces the stock file of that name. A name no stock file has is simply added.
- **Tables replace whole.** `data/sound/sound.snd` (the music slot table) and `data/sound/radio.csv` (radio messages) can only be replaced as whole files.
- **Scripts name the file.** A mission script plays a streamed sound with `playWave`; the engine takes the file name part and opens `data/sound/<name>.wav` through the mod layers.

What is in `data/sound/`:

| File | What it is | Can a mod change it? |
|---|---|---|
| `*.wav`: music `music00` to `music33`, briefing and mission speech such as `mc2_01`, cinematic audio such as `cinema1` | Streamed audio, played from disk | Yes. The same name replaces the stock file; a new name adds a sound |
| `sound.snd` | A FIT table. Its `[DigitalMusic]` block maps music slot numbers to file names | Whole file only |
| `radio.csv` | Radio message table | Whole file only |
| `betty.pak`, `support.pak` and the other `.pak` sound packs | Short samples: computer voice, effects | Whole file only; no tool packs or unpacks them |

## Walkthrough

The example script is `docs/howto/examples/add-a-sound/make_sound_mod.py`; its `mod.json` is next to it.

### 1. Find the sound to replace

Music slots are named in the stock `data/sound/sound.snd`. Slot 27 is the main-menu loop:

```
st DMS27 = "music27"		//"Bandits444s" - Splash Screen Loop
b DMSLoop27 = t
```

To read the table yourself, from the `modkit` folder:

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/sound/sound.snd
```

A replacement keeps the file name, `music27.wav`, so the table does not change.

### 2. Write the wave files

`make_sound_mod.py` synthesizes both files as 16-bit PCM, mono, 22050 Hz:

```python
def write_wav(path, notes, seconds_each, volume=0.35):
    ...
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(bytes(frames))
...
    write_wav(os.path.join(out, "data", "sound", "music27.wav"), [220, 330], 2.0)
    write_wav(os.path.join(out, "data", "sound", "howto_chime.wav"), [523, 659, 784], 0.35)
```

For your own sounds, any wave file the game can decode works: PCM, IEEE float, or the Microsoft ADPCM that the stock music uses. The sample rate and channel count do not matter; the game converts them.

### 3. Play the new sound from a mission script

The script copies `howto_01.abl` from `howto-campaign` and makes two edits: the line that played the stock officer voice now plays the chime, and the chime is also played first thing in the mission. The resulting lines in `data/missions/howto_01.abl`:

```
		ScenarioResult = PLAYING;
		playWave("data\sound\howto_chime.wav", -1); //howto: chime at mission start
...
					playWave("data\sound\howto_chime.wav", -1); //Tac Officer VO plays
```

### 4. Build the mod

From the `modkit` folder:

```
py -3 docs/howto/examples/add-a-sound/make_sound_mod.py ..
```

Expected output: `wrote ..\mods\howto-sound`. The folder holds `mod.json`, `data/sound/music27.wav`, `data/sound/howto_chime.wav` and `data/missions/howto_01.abl`. Its `mod.json`:

```json
{
  "id": "howto-sound",
  "name": "How-to example: replace and add streamed sounds",
  "type": "assets",
  "version": "1.0.0",
  "description": "Replaces the main-menu music loop and adds a new chime that the Howto Ridge mission plays.",
  "dependencies": [
    "howto-campaign"
  ]
}
```

### 5. Run it

From a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=howto-sound
set MC2_DEV=1
set MC2_REBUILD_MOD_CACHE=1
set MC2_LOG=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe >stderr.log 2>&1
```

The main menu plays the two-note tone instead of the stock loop. Start Howto Ridge (see [add-a-campaign.md](add-a-campaign.md)) and the chime plays as the mission begins. From a source checkout the test harness starts the mission directly:

```
py -3 scripts/run_smoke.py --exe <game>/mc2.exe --mission howto_01 --allow-any-mission --duration 20
```

## How it works

- Every streamed sound is opened through the same mod lookup as other data files: the active mod, then its dependencies, then the game.
- `MC2_LOG_FILE_RESOLVE=1` (with `MC2_DEV=1`) prints a `[mod-hit]` line for each file a mod supplies: the mod id, the game path, then the file that was opened.
- The wave is decoded and resampled to the mixer's format off the main thread (`GameOS/gameos/wav_worker.h`). A file that cannot be decoded is skipped with a log line, and the game carries on with that one sound silent.

## Check it worked

`stderr.log` has:

```
[mod-hit] [howto-sound] data/sound/music27.wav -> <game>\mods\howto-sound/data/sound/music27.wav
[mod-hit] [howto-sound] data/sound/howto_chime.wav -> <game>\mods\howto-sound/data/sound/howto_chime.wav
```

The second line appears when the mission starts, followed by an `[AUDIO_START] ... path=data/sound/howto_chime.wav` line. With the mod off neither `[mod-hit]` line appears and the stock sounds play.

## Best practices

**Do**

- Keep the stock file name when you replace a sound, so no table has to change.
- Ship only the wave files you changed.

**Don't**

- Don't rename an MP3 or OGG file to `.wav`: it is not a wave file and is not played.
- Don't expect a new music slot from a wave file alone. Slot numbers come from `sound.snd`, which is replaced whole.
- Don't change the column count of `radio.csv` if you replace it. Keep the header and every row's column count.

**Debugging**

| What you see in `stderr.log` | Cause |
|---|---|
| `[MOD] streamed audio 'data/sound/howto_chime.wav': not a readable wave file; it is not played` | the file is not a wave file the game can decode |
| `[MOD] streamed audio 'data\sound\howto_nosuch.wav' not found (looked for data/sound/<name>.wav in the mods and the game); it is not played` | a script names a file no mod and no game layer holds; printed once per name |
| `[MOD] streamed audio '...' could not be opened or is not a readable wave; it is not played` | the same for a music slot |
| no `[mod-hit]` line | the mod is not on, `MC2_LOG`, `MC2_DEV` or `MC2_LOG_FILE_RESOLVE` is not set, or the mod was loaded before you added the file: start once with `MC2_DEV=1` and `MC2_REBUILD_MOD_CACHE=1` |

## Limits

- A new music slot or radio message means replacing `sound.snd` or `radio.csv` whole; there is no add-a-row file for them yet.
- Short samples in `betty.pak`, `support.pak` and the other sound packs cannot be replaced one by one.
- Weapons, pilots and messages can still point at an existing sound by name or number; see [add-a-weapon.md](add-a-weapon.md) and [add-a-pilot.md](add-a-pilot.md).

## Verification

- Run on a development build that is part of 0.1.3, with the example mods: the menu run logged the `[mod-hit]` line for `music27.wav`; the Howto Ridge run logged the `[mod-hit]` line for `howto_chime.wav` and its `[AUDIO_START]` line, with no content errors. A wave file replaced by text gave the "not a readable wave file" line and the mission ran on; a script naming a missing wave gave the "not found" line. These were checked in the log; nobody listened to the sound. The bandit-alert line was not reached in a 20 second run.
- Run for this page: steps 1 and 4 from a copy of the 0.1.3 `modkit` folder inside a game folder.
- Checked offline: the unit test `ModAudio/streamed audio resolves stock < mod: override by name, add by name, bad entry, no-mod identical` (`tests/unit/test_audio_backend.cpp`).
- Not run: the New Campaign route to Howto Ridge with this mod.

## Related

- [add-a-mission.md](add-a-mission.md): the Howto Ridge mission and its script.
- [add-an-effect.md](add-an-effect.md): the visual side of a weapon.
- [package-a-mod.md](package-a-mod.md): `mod.json`, dependencies and switching a mod on.
