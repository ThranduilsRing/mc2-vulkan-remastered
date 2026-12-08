<!-- doc-status: current | howto-b 2026-12-07 | status: research only, no worked example possible yet -->
# How do I add a sound?

Goal: play your own sound (a new weapon report, a radio line, a music track) in the game.

Status: this page does not have a worked example, because I could not make one work from a mod. It records what the sound files are, which of them a mod can replace, and what is missing. Related pages: [add-a-weapon.md](add-a-weapon.md), [add-an-effect.md](add-an-effect.md), [add-a-pilot.md](add-a-pilot.md), [add-a-mission.md](add-a-mission.md).

## You need

- The released game. Everything below is in your install's `data/sound/` folder (322 files in the install I used) or inside `paks/stock.mc2pak`.
- To read a table: `py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/sound/radio.csv`.

## What is in `data/sound/`

| File | What it is | Can a mod replace it? |
|---|---|---|
| `sound.snd` | FIT text table that maps sound slots to names: the `[DigitalMusic]` block maps music slot numbers to file names (`st DMS27 = "music27"`, `b DMSLoop27 = t`), and there are blocks for sound effects | Yes, whole file, like any `data/` file |
| `radio.csv` | The radio message table. Header: `title,priority,shelflife,movie,styles,style1%,style2%,style3%,pilot id?,map to`. A row is a message such as `RADIO_ACK`; `styles` and the `style%` columns split it between voice styles; `pilot id?` says whether the pilot's own voice set is used | Yes, whole file |
| `*.wav` (music, mission dialogue such as `mc2_10a.wav`, cinematic audio such as `cinema1.wav`) | Streamed audio, played straight from disk | No (see below) |
| `betty.pak`, `support.pak` and the sound-effect packs | Packet files holding the short samples (the computer voice, effects) | Whole file only, and you would have to write the packet format yourself |

## What I found about replacing streamed audio

The code that starts music and speech (`SoundSystem::playDigitalMusic` and the other streamed starts in `mclib/soundsys.cpp`) first asks the mod-aware file system "does `data/sound/<name>.wav` exist?" and then hands the plain path to the audio device, which opens it straight from the install folder. A mod's `data/sound/<name>.wav` is therefore seen as present but never actually played. The repository's own example `docs/modding/examples/texture-override` documents the same finding (its synthesized chime is the music-slot-27 replacement that does not play). I read the code paths; I did not run a listening test of my own.

Short samples that live in the packet files are read through the normal file class, so shadowing a whole pack with a mod works in principle. Nothing in the released game can build or edit those packs, so you would need your own packer. I did not try.

## What does work today

- Reuse. Weapons, pilots and radio messages refer to sounds by name or id. Point your new weapon, pilot or message at an existing sound: a new pilot uses a stock `pilotAudio` set (see [add-a-pilot.md](add-a-pilot.md)); a new weapon row reuses the sounds of the weapon whose effect it copies (see [add-a-weapon.md](add-a-weapon.md)).
- Edit `radio.csv` or `sound.snd` in a mod to change which existing sound plays when.

## Check it worked

There is nothing to check for a new sound. If you try a drop-in, set `MC2_LOG_FILE_RESOLVE=1` and look for a `[mod-hit]` line naming your file: it proves the existence check saw the file, not that you will hear it.

## Common mistakes

- Replacing a streamed `.wav` in a mod and expecting to hear it. The stock file plays.
- Saving an ADPCM-compressed wave and a PCM one with the same name and wondering which was played: the stock music files are Microsoft ADPCM, which Python's `wave` module cannot read. Streams are declared as 16-bit mono in `sound.snd`.
- Writing `radio.csv` with a changed column count. Keep the header and every row's column count.

## Limits

- No new streamed sound can be added from a mod in this release. A small engine change (open streamed audio through the mod-aware file class) would unblock music, speech and mission dialogue.
- No tool packs or unpacks `betty.pak` and the other packet files.
- No per-weapon sound column exists in the weapon table; effects and sounds are bound elsewhere.
