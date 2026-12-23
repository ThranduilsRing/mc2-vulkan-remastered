"""963: the verdicts and the inputs of the refused-join proof; starts no game."""
from pathlib import Path
import re
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import run_mp_refused_join_proof as proof  # noqa: E402

HOST = "A player tried to join. " + proof.versions(12, 11)
GUEST = proof.versions(11, 12)


def test_the_expected_words_are_the_words_of_the_game():
    source = (ROOT / "code/net/session.cpp").read_text(encoding="utf-8")
    for words in ("The two players have different versions of the game (this PC: ", ", other PC: ", "). Install the same version on both PCs.",
                  "CpuPhongRetire is ", " on this PC and ", "Set the same value in options.cfg on both PCs, then restart the game.",
                  "A player tried to join. ", proof.ENDED_BY_GUEST):
        assert words in source
    header = (ROOT / "code/net/session.h").read_text(encoding="utf-8")
    assert f"protocolVersion = {proof.GAME_NUMBER};" in header
    menu = (ROOT / "code/mainmenu.cpp").read_text(encoding="utf-8")
    for words in ("[COOP_UI] lobby opened ", "[COOP_UI] lobby error: ", "[COOP_UI] lobby notice: handshake refused: "):
        assert words in menu


def test_refusal_passes_only_with_both_right_reasons_in_time():
    assert proof.judge_refusal("guest-version", [HOST], [GUEST], 10.0, (10.5, 14.9)) == []
    assert "host gave no reason" in proof.judge_refusal("guest-version", [], [GUEST], 10.0, (None, 11.0))[0]
    assert "guest gave no reason" in proof.judge_refusal("guest-version", [HOST], [], 10.0, (11.0, None))[0]
    assert "limit" in proof.judge_refusal("guest-version", [HOST], [GUEST], 10.0, (11.0, 15.1))[0]
    # The numbers of the other case, exchanged numbers, or two reports of one refusal are wrong.
    assert len(proof.judge_refusal("host-version", [HOST], [GUEST], 10.0, (11.0, 11.0))) == 2
    assert proof.judge_refusal("guest-version", [HOST], [proof.versions(12, 11)], 10.0, (11.0, 11.0))
    assert proof.judge_refusal("guest-version", [HOST, HOST], [GUEST], 10.0, (11.0, 11.0))


def test_option_refusal_names_the_option_and_both_values():
    guest = proof.option("FALSE", "TRUE")
    for host in ("A player tried to join. " + proof.option("TRUE", "FALSE"), proof.ENDED_BY_GUEST):
        assert proof.judge_refusal("option", [host], [guest], 0.0, (1.0, 1.0)) == []
    assert proof.judge_refusal("option", [HOST], [guest], 0.0, (1.0, 1.0))
    assert proof.judge_refusal("option", [proof.ENDED_BY_GUEST], [proof.option("TRUE", "FALSE")], 0.0, (1.0, 1.0))


def test_an_ordinary_failure_may_not_speak_of_versions():
    lost = "[COOP_UI] lobby error: MP peer disconnected\n"
    assert proof.judge_ordinary(lost) == []
    assert proof.judge_ordinary("")
    assert proof.judge_ordinary(lost + "[COOP_UI] lobby error: handshake refused: " + GUEST + "\n")


def test_reasons_are_read_from_the_lobby_and_from_the_command_line_rows(tmp_path):
    (tmp_path / "stderr.log").write_text(
        f"[COOP_UI] lobby opened role=host\n[COOP_UI] lobby notice: handshake refused: {HOST}\nMultiplayer: handshake refused: {GUEST}\n",
        encoding="utf-8")
    assert proof.reasons(tmp_path) == [HOST, GUEST]
    assert proof.is_open(tmp_path, "lobby") and not proof.is_open(tmp_path, "direct")
    (tmp_path / "session.trace").write_text("LISTENING\n", encoding="utf-8")
    assert proof.is_open(tmp_path, "direct")


def test_options_file_gets_the_value_once_and_keeps_the_rest():
    text = "FITini\n[MechCommander2]\nb CpuPhongRetire = TRUE\nl ResolutionX = 800\n[Other]\nb CpuPhongRetire = TRUE\nFITend\n"
    new = proof.options_with(text, "FALSE")
    assert new.splitlines() == ["FITini", "[MechCommander2]", "b CpuPhongRetire = FALSE", "l ResolutionX = 800", "[Other]", "FITend"]
    assert proof.options_with(new, "FALSE") == new
    with pytest.raises(ValueError):
        proof.options_with("FITini\nFITend\n", "FALSE")


@pytest.mark.parametrize("case,rows", [
    ("guest-version", {"refused": "0 0 protocol 11"}),
    ("host-version", {"host": "0 0 protocol 13", "player": "0 0 protocol 13"}),
    ("option", {}),
])
def test_only_the_refused_game_differs(tmp_path, case, rows):
    install = tmp_path / "install"
    install.mkdir()
    (install / "options.cfg").write_text("FITini\n[MechCommander2]\nFITend\n", encoding="utf-8")
    for role in ("host", "refused", "player"):
        proof.prepare(tmp_path / role, install, case, role, 900)
        found = re.findall(r"^0 0 protocol \d+$", (tmp_path / role / "orders.txt").read_text(encoding="utf-8"), re.M)
        assert found == ([rows[role]] if role in rows else [])
        if case == "option":
            value = "FALSE" if role == "refused" else "TRUE"
            assert f"b CpuPhongRetire = {value}\n" in (tmp_path / role / "options.cfg").read_text(encoding="utf-8")
    assert (install / "options.cfg").read_text(encoding="utf-8") == "FITini\n[MechCommander2]\nFITend\n"


def test_arguments():
    args = proof.arguments(["--install", ".", "--out", "x"])
    assert len(args.rows) == 7 and ("host-dies", "direct") not in args.rows
    with pytest.raises(SystemExit):
        proof.arguments(["--install", ".", "--out", "x", "--ticks", "10"])
    with pytest.raises(SystemExit):
        proof.arguments(["--install", ".", "--out", "x", "--case", "host-dies", "--way", "direct"])
