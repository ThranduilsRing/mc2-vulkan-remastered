<!-- doc-status: current | mod-proofs-1 2026-12-07 | status: verified by doing (build cd819d319): replaced menu music, added chime at mission start, bad wave and missing file both logged; heard by log only, nobody listened -->
# How do I add a sound?

Goal: play your own sound (a replacement music loop, a radio or briefing line, a new chime) in the game.

Status: streamed audio (every `data/sound/*.wav`) is opened through the same mod layers as other data files. A mod's `data/sound/<name>.wav` replaces the stock file of that name, and a name no stock file has is simply added. A unit test proves the resolution (see "Check it worked"). The in-game run is listed below as exact steps and is not yet recorded. Related pages: [add-a-weapon.md](add-a-weapon.md), [add-an-effect.md](add-an-effect.md), [add-a-pilot.md](add-a-pilot.md), [add-a-mission.md](add-a-mission.md).

## You need

- The released game and the example mods from [add-a-mission.md](add-a-mission.md) (`howto-campaign`, `howto-weapons`, `howto-werewolf`) in `<game>/mods/`.
- Python 3 to run the example generator `docs/howto/examples/add-a-sound/make_sound_mod.py`. It synthesizes its own audio; nothing is copied from the game.
- To read a stock table: `py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/sound/sound.snd`.

## What is in `data/sound/`

| File | What it is | Can a mod change it? |
|---|---|---|
| `*.wav` (music `music00`..`music33`, briefing and mission dialogue such as `mc2_01`, cinematic audio such as `cinema1`) | Streamed audio, played from disk | Yes. Same name replaces the stock file; a new name adds a sound |
| `sound.snd` | FIT table: the `[DigitalMusic]` block maps music slot numbers to file names (`st DMS27 = "music27"`, `b DMSLoop27 = t`) | Whole file only. To use a new name as a music slot you replace the table |
| `radio.csv` | Radio message table | Whole file |
| `betty.pak`, `support.pak` and the sound-effect packs | Packet files with the short samples (computer voice, effects) | Whole file only; no tool packs or unpacks them |

A new streamed sound is reached by name from mod data that can name a file. The mission script command `playWave("data\sound\<name>.wav", -1)` is the simplest: the engine uses the file name part and opens `data/sound/<name>.wav` through the mod layers.

Use 16-bit PCM wave files. The stock music is Microsoft ADPCM, which Python's `wave` module cannot write or read; write PCM instead. The sample rate does not matter, the engine resamples.

## Worked example: replace one sound, add one

The example mod `howto-sound` replaces the main-menu loop `music27` and adds `howto_chime`, which the Howto Ridge mission plays at its start in place of the stock briefing voice.

1. Build the mod folder (generates both wave files and the edited mission script):

   ```
   py -3 docs/howto/examples/add-a-sound/make_sound_mod.py <game>
   ```

   This writes `<game>/mods/howto-sound/` with `mod.json`, `data/sound/music27.wav`, `data/sound/howto_chime.wav` and `data/missions/howto_01.abl` (the one line `playWave("data\sound\mc2_01.WAV", -1);` changed to `playWave("data\sound\howto_chime.wav", -1);`).

2. Start the game with the mod active and file-resolve logging on:

   ```
   set MC2_ACTIVE_MOD=howto-sound
   set MC2_LOG_FILE_RESOLVE=1
   set MC2_REBUILD_MOD_CACHE=1
   ```

   Main menu: you hear the two-note tone instead of the stock loop. Start the Howto Ridge mission (from a source checkout: `py -3 scripts/run_smoke.py --exe <game>/mc2.exe --mission howto_01 --allow-any-mission --duration 20`): you hear the three-note chime at the start.

## Check it worked

Expected log lines (mod id, key, then the file that was opened):

```
[mod-hit] [howto-sound] data/sound/music27.wav -> <game>/mods/howto-sound/data/sound/music27.wav
[mod-hit] [howto-sound] data/sound/howto_chime.wav -> <game>/mods/howto-sound/data/sound/howto_chime.wav
```

With the mod off neither line appears and the stock `music27.wav` and `mc2_01.wav` play as before. A mod file that cannot be read as a wave, or a name no layer holds, logs `[MOD] streamed audio '<path>' ... it is not played`, and the game carries on silent for that sound.

Offline check: the unit test `ModAudio/streamed audio resolves stock < mod: override by name, add by name, bad entry, no-mod identical` (`tests/unit/test_audio_backend.cpp`) opens streamed audio through the engine's own stream class and checks: no mod gives the stock file; a mod file of the same name wins; a mod-only name opens only with the mod; an unreadable mod file fails the open without a crash.

Verified by doing (build cd819d319, proof `G:/mc2-proofs/mod-proofs-1/audio/`): the menu run (`run_smoke.py --menu-shot`) logs `[mod-hit] [howto-sound] data/sound/music27.wav`; the Howto Ridge run logs `[mod-hit] [howto-sound] data/sound/howto_chime.wav` and `[AUDIO_START] ... path=data/sound/howto_chime.wav` at the start of the mission, with `Content errors: howto_01=0`. A wave file replaced by text gives `[MOD] streamed audio 'data/sound/howto_chime.wav': not a readable wave file; it is not played` and the mission runs on. A script that names a wave nobody ships gives `[MOD] streamed audio 'data\sound\howto_nosuch.wav' not found (looked for data/sound/<name>.wav in the mods and the game); it is not played`, once per name. This was checked from the log; nobody listened to the sound. The stock bandit-alert line in the script is also replaced, but it needs the bandits to power up, so it was not reached in a 20 s run.

## Common mistakes

- Saving a wave file that is not PCM (ADPCM, or an MP3 renamed to `.wav`): the open fails and the log names the file.
- Changing the mod and not seeing the change: set `MC2_REBUILD_MOD_CACHE=1` once after adding a file to a mod that was already indexed.
- Expecting a new music slot from a wave file alone: slot numbers come from `sound.snd`, which is replaced whole.
- Writing `radio.csv` with a changed column count. Keep the header and every row's column count.

## Limits

- A new music slot or radio message means replacing `sound.snd` or `radio.csv` whole; there is no add-a-row layer for them yet.
- Short samples in `betty.pak`, `support.pak` and the effect packs cannot be replaced one by one.
- Reuse still works for weapons, pilots and messages: point them at an existing sound by name or id (see [add-a-weapon.md](add-a-weapon.md), [add-a-pilot.md](add-a-pilot.md)).
