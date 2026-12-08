#!/usr/bin/env python3
"""Build the howto-sound example mod: two original sounds and one mission-script line.

  py -3 make_sound_mod.py <game>

Writes <game>/mods/howto-sound/ containing
  data/sound/music27.wav      replaces the stock main-menu loop by name (a slow two-note tone, generated here)
  data/sound/howto_chime.wav  a NEW sound no stock file has (a short three-note chime, generated here)
  data/missions/howto_01.abl  the Howto Ridge script from the howto-campaign mod with its opening line
                              changed to play howto_chime instead of the stock briefing voice

All audio is synthesized by this script; nothing is copied from the game. Needs the howto-campaign mod
from add-a-mission.md under <game>/mods/ (its script is the one that gets the edited line).
"""
import json
import math
import os
import shutil
import struct
import sys
import wave

RATE = 22050  # sound.snd declares streams as 16-bit mono


def write_wav(path, notes, seconds_each, volume=0.35):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    frames = bytearray()
    for hz in notes:
        n = int(RATE * seconds_each)
        for i in range(n):
            fade = min(1.0, i / 400.0, (n - i) / 2000.0)  # no clicks at note edges
            frames += struct.pack("<h", int(32767 * volume * fade * math.sin(2 * math.pi * hz * i / RATE)))
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(bytes(frames))


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    game = sys.argv[1]
    out = os.path.join(game, "mods", "howto-sound")
    write_wav(os.path.join(out, "data", "sound", "music27.wav"), [220, 330], 2.0)
    write_wav(os.path.join(out, "data", "sound", "howto_chime.wav"), [523, 659, 784], 0.35)
    src = os.path.join(game, "mods", "howto-campaign", "data", "missions", "howto_01.abl")
    text = open(src, encoding="latin-1", newline="").read()
    old = r'playWave("data\sound\mc2_01.WAV", -1);'
    if old not in text:
        sys.exit("howto_01.abl does not contain the expected opening playWave line: " + old)
    dst = os.path.join(out, "data", "missions", "howto_01.abl")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    open(dst, "w", encoding="latin-1", newline="").write(text.replace(old, r'playWave("data\sound\howto_chime.wav", -1);'))
    shutil.copyfile(os.path.join(os.path.dirname(os.path.abspath(__file__)), "mod.json"), os.path.join(out, "mod.json"))
    print("wrote", out)


if __name__ == "__main__":
    main()
