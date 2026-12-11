"""GAMEPLAY-01: every extra missile of a rack must keep its 1/N share of the rack damage.

connect() copies the shot through WeaponShotInfo::init, whose 0.25 quantisation truncates a 1/20 share to 0.0 (measured:
19 of 20 LRM/20 missiles dealt 0). splitSalvo must restore the share on each extra after its connect().
"""
import re
from pathlib import Path

SRC = (Path(__file__).resolve().parents[2] / "code" / "weaponbolt.cpp").read_text(encoding="utf-8", errors="replace")


def test_split_salvo_restores_share_on_extras():
    body = SRC[SRC.index("void WeaponBolt::splitSalvo"):SRC.index("void WeaponBolt::submitDamage")]
    loop = re.search(r"for \(long i = 0; i < launched - 1; \+\+i\) \{(.*?)\n\t\}", body, re.S)
    assert loop, "extras loop not found"
    text = loop.group(1)
    assert text.index("->connect(") < text.index("extra[i]->weaponShot.damage = weaponShot.damage;")
