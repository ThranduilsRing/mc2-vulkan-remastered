"""961: offline checks of the developer-key proof and of its list against the game's own table. No game, no card."""
from pathlib import Path
import re

import pytest

import run_mp_debug_keys_proof as proof

ROOT = Path(__file__).resolve().parents[2]


def row(key, result, step=100):
    return f"[DEV_KEY v1] key={key} result={result} step={step}\n"


def green_text(keys):
    return "".join(row(key, "used" if key in proof.PICTURE else "refused") for key in keys)


def test_the_proof_presses_every_key_of_the_table():
    table = re.findall(r'\{DevKey::\w+, "(\w+)", (true|false)\}', (ROOT / "code/match_keys.h").read_text(encoding="utf-8"))
    assert {name for name, _ in table} == set(proof.KEYS)
    assert {name for name, in_match in table if in_match == "true"} == set(proof.PICTURE)


def test_every_table_key_is_asked_for_in_the_game():
    header = (ROOT / "code/match_keys.h").read_text(encoding="utf-8")
    names = re.findall(r'\{DevKey::(\w+), "', header)
    files = [*(ROOT / "code").glob("mission*.cpp"), ROOT / "code/mechcmd2_frame.cpp"]
    code = "".join(path.read_text(encoding="utf-8", errors="replace") for path in files)
    for name in names:
        assert re.search(rf"mayUse\((?:mc2::match::)?DevKey::{name}\)", code), name


def test_mission_init_resets_the_switches_for_the_match():
    text = (ROOT / "code/mission_init.cpp").read_text(encoding="utf-8")
    assert text.index("mc2::net::beginMission(") < text.index("resetLocalSwitches(mc2::net::active());")


def test_green_rows():
    assert proof.rows_verdict("noise\n" + green_text(proof.KEYS), list(proof.KEYS), match=True) == ""


@pytest.mark.parametrize("text,keys,what", [
    ("", ["win"], "win"),
    (row("win", "used"), ["win"], "win"),
    (row("win", "refused") * 2, ["win"], "win"),
    (row("frame_rate", "refused"), ["frame_rate"], "frame_rate"),
    (row("win", "refused") + row("lose", "refused"), ["win"], "nobody pressed"),
])
def test_bad_rows_in_a_match(text, keys, what):
    assert what in proof.rows_verdict(text, keys, match=True)


def test_solo_rows_are_used_and_the_step_key_is_pressed_twice():
    assert proof.rows_verdict(row("win", "used") + row("stop_steps", "used") * 2, ["stop_steps", "win"], match=False) == ""
    assert "stop_steps" in proof.rows_verdict(row("stop_steps", "used"), ["stop_steps"], match=False)


def test_a_chord_lets_every_key_go_and_the_step_key_is_a_short_press():
    assert "key R" in proof.chord_script("stop_steps")
    script = proof.chord_script("never_end")
    downs = [line[8:] for line in script if line.startswith("keydown ")]
    ups = [line[6:] for line in script if line.startswith("keyup ")]
    assert sorted(downs) == sorted(ups) == sorted([*proof.ALL, "C"])


def test_first_difference_and_stop(tmp_path):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer, last in zip(peers, ("9", "8")):
        peer.mkdir()
        (peer / "session.trace").write_text(f"H 1 a b c d e\nH 2 a b c d {last}\nSTOP MP simulation differs\nH 3 par", encoding="utf-8")
    assert proof.first_difference(peers) == 2
    assert proof.stop_row(peers).startswith("STOP ")


def test_launching_puts_the_runner_back():
    before = proof.base.nofocus.spawn
    with pytest.raises(RuntimeError), proof.launching(lambda argv, env: None):
        assert proof.base.nofocus.spawn is not before
        raise RuntimeError
    assert proof.base.nofocus.spawn is before


@pytest.mark.parametrize("extra", [
    ["--case", "keys", "--expect", "red"], ["--case", "keys", "--keys", "nope"], ["--case", "solo", "--expect", "red"],
    ["--case", "keys", "--repeat", "0"],
])
def test_refused_arguments(extra, tmp_path):
    with pytest.raises(SystemExit):
        proof.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "o"), *extra])
