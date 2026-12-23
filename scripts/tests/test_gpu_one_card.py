"""GPU_ONE_CARD kill-switch: one lease slot on the named XTX (owner 11-21 after driver crashes)."""
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from smoke_lib import host_lease as hl

ROWS = [{"name": "AMD Radeon RX 7900 XTX", "uuid": "d", "display": True},
        {"name": "AMD Radeon RX 7900 XTX", "uuid": "l", "display": False}]


def _setup(monkeypatch, tmp_path, text):
    fake = SimpleNamespace(adapters=lambda: ROWS, selector=lambda r: f"{r['name']}@{r['uuid']}")
    monkeypatch.delenv("MC2_TEST_NO_ONE_CARD", raising=False)   # these tests exercise the switch itself
    monkeypatch.setattr(hl, "redirected", lambda: False)
    monkeypatch.setattr(hl, "runtime_lane_adapter", lambda: ROWS[1])
    monkeypatch.setattr(hl, "_gpu_adapters", lambda: fake)
    path = tmp_path / "GPU_ONE_CARD"
    if text is not None:
        path.write_text(text, encoding="utf-8")
    monkeypatch.setattr(hl, "ONE_CARD_PATH", path)


def test_no_file_keeps_both_cards(monkeypatch, tmp_path):
    _setup(monkeypatch, tmp_path, None)
    assert [d[-1] for d in hl.lane_devices()] == ["d", "l"]


def test_display_pins_display_card(monkeypatch, tmp_path):
    _setup(monkeypatch, tmp_path, "display\n")
    assert [d[-1] for d in hl.lane_devices()] == ["d"]
    assert hl.slot_count() == 1


def test_lane_pins_non_display_card(monkeypatch, tmp_path):
    _setup(monkeypatch, tmp_path, "LANE")
    assert [d[-1] for d in hl.lane_devices()] == ["l"]


def test_unknown_value_keeps_both(monkeypatch, tmp_path):
    _setup(monkeypatch, tmp_path, "nonsense")
    assert len(hl.lane_devices()) == 2


def test_one_visible_card_falls_back_to_one_slot(monkeypatch, tmp_path):
    """11-22: only one XTX visible -> runtime detection fails -> GPU_SPLIT; the switch must still leave one slot (review P1-1)."""
    _setup(monkeypatch, tmp_path, "display")
    monkeypatch.setattr(hl, "runtime_lane_adapter", lambda: None)
    split = tmp_path / "GPU_SPLIT"
    split.write_text("slot0=AMD" + chr(10) + "slot1=AMD" + chr(10), encoding="utf-8")
    monkeypatch.setattr(hl, "GPU_SPLIT_PATH", split)
    assert hl.lane_devices() == ("AMD",)
    assert hl.slot_count() == 1
    (tmp_path / "GPU_ONE_CARD").unlink()
    assert hl.lane_devices() == ("AMD", "AMD")


def test_named_card_missing_keeps_one_slot(monkeypatch, tmp_path):
    _setup(monkeypatch, tmp_path, "display")
    only_lane = [ROWS[1]]
    monkeypatch.setattr(hl, "_gpu_adapters", lambda: SimpleNamespace(adapters=lambda: only_lane,
                                                                    selector=lambda r: f"{r['name']}@{r['uuid']}"))
    assert [d[-1] for d in hl.lane_devices()] == ["l"]


def test_exclusive_hold_uses_switch_card(monkeypatch, tmp_path):
    """Review P1-2: an exclusive (gate) hold launched on the non-display card even with GPU_ONE_CARD=display."""
    _setup(monkeypatch, tmp_path, "display")
    monkeypatch.setattr(hl, "_records", lambda: [("x", {"exclusive": True})])
    monkeypatch.setattr(hl, "_ours", lambda rec: True)
    assert hl.held_device()[-1] == "d"
    (tmp_path / "GPU_ONE_CARD").unlink()
    assert hl.held_device()[-1] == "l"


def test_pytest_isolation_hides_live_file(monkeypatch, tmp_path):
    _setup(monkeypatch, tmp_path, "display")
    monkeypatch.setenv("MC2_TEST_NO_ONE_CARD", "1")
    assert hl.one_card_mode() == ""
    assert [d[-1] for d in hl.lane_devices()] == ["d", "l"]


# ---------------------------------------------------------------- games side by side (owner 12-23)
def _one_visible_card(monkeypatch, tmp_path, text):
    _setup(monkeypatch, tmp_path, text)
    monkeypatch.setattr(hl, "runtime_lane_adapter", lambda: None)
    split = tmp_path / "GPU_SPLIT"
    split.write_text("slot0=AMD\nslot1=AMD\n", encoding="utf-8")
    monkeypatch.setattr(hl, "GPU_SPLIT_PATH", split)


@pytest.mark.parametrize("games", [2, 4, 6])
def test_one_card_gives_several_games_a_place(monkeypatch, tmp_path, games):
    """12-16 to 12-23 the one card gave ONE place and nobody saw it: every lane waited for every other lane's small game."""
    _one_visible_card(monkeypatch, tmp_path, f"display games={games}\n")
    assert hl.one_card_mode() == "display" and hl.lane_devices() == ("AMD",) * games and hl.slot_count() == games
    monkeypatch.delenv("MC2_NO_CPU_PIN", raising=False)
    monkeypatch.setattr(hl.sys, "platform", "win32")
    masks = [hl.affinity_mask(i) for i in range(games)]
    assert hl.eligible_slots("AMD") == list(range(games)) and sum(m.bit_count() for m in masks) == sum(masks).bit_count()   # no two places overlap


def test_small_games_share_the_cpus_that_never_compile_and_a_timing_run_keeps_its_own(monkeypatch, tmp_path):
    _one_visible_card(monkeypatch, tmp_path, "display games=4")
    monkeypatch.delenv("MC2_NO_CPU_PIN", raising=False)
    monkeypatch.setattr(hl.sys, "platform", "win32")
    monkeypatch.setattr(hl.os, "cpu_count", lambda: 32)
    monkeypatch.setattr(hl, "_cpu_split", lambda: {"game0": 0x3, "game1": 0xC, "compile": 0xFFFFFF00})
    a, b = {"affinity_mask": 0x3}, {"affinity_mask": 0x30}
    assert hl._game_mask([a, b], [a]) == hl._game_mask([a, b], [b]) == hl._game_mask([a], [a]) == 0xFF
    timing = {"affinity_mask": 0xFF, "exclusive": True}
    assert hl._game_mask([timing], [timing]) == 0xF
    (tmp_path / "GPU_ONE_CARD").write_text("display", encoding="utf-8")
    assert hl._game_mask([a], [a]) == 0xF


def test_an_older_checkout_that_cannot_use_a_free_place_does_not_stop_the_line(monkeypatch):
    old, new, timing = {"id": "o"}, {"id": "n", "places": 4}, {"id": "t", "exclusive": True}
    taken = {0, 1}
    monkeypatch.setattr(hl, "slot_count", lambda: 4)
    monkeypatch.setattr(hl, "slot_path", lambda i: i)
    monkeypatch.setattr(hl, "_read", lambda i: {"pid": 1} if i in taken else None)
    monkeypatch.setattr(hl, "_holder_alive", bool)
    assert hl._first([old, new], True) is new and hl._first([timing, new], True) is timing
    taken.remove(1)
    assert hl._first([old, new], True) is old


def test_a_host_that_names_its_card_also_gives_two(monkeypatch, tmp_path):
    _setup(monkeypatch, tmp_path, "display games=2")
    assert [d[-1] for d in hl.lane_devices()] == ["d", "d"]


def test_a_merge_capture_stage_leaves_the_other_place_to_the_lanes(monkeypatch, tmp_path):
    import merge_gate
    _one_visible_card(monkeypatch, tmp_path, "display games=2")
    opened, held = [], []
    monkeypatch.setattr(hl, "open_gate_window", lambda *a: opened.append(a))
    monkeypatch.setattr(hl, "close_gate_window", lambda: None)
    with hl.gate_capture_lease("abc", "capture-after"):
        assert not opened
    (tmp_path / "GPU_ONE_CARD").write_text("display", encoding="utf-8")
    with hl.gate_capture_lease("abc", "capture-after"):
        assert opened
    monkeypatch.setattr(hl, "hold", lambda tag, **kw: held.append(kw) or 1)
    monkeypatch.setattr(merge_gate, "_release_game_batch", lambda *a: None)
    monkeypatch.delenv("MC2_HOST_LEASE_BATCH", raising=False)
    with merge_gate.game_batch():
        assert not held[0].get("exclusive")


def test_counts_that_make_no_sense(monkeypatch, tmp_path):
    for text, want in (("display", 1), ("display games=x", 1), ("display games=0", 1), ("display games=9", 6), ("", 1)):
        _one_visible_card(monkeypatch, tmp_path, text)
        assert hl.games_per_card() == want, text


def test_only_4k_and_timing_runs_ask_for_the_card_alone(monkeypatch):
    for name in ("MC2_CAPTURE_RES", "MC2_WIDTH", "MC2_HEIGHT"):
        monkeypatch.delenv(name, raising=False)
    assert hl._asks_alone(["scripts/profile_4k.py"]) and hl._asks_alone(["scripts/run_battle_bench.py"])
    assert hl._asks_alone(["scripts/run_visual_capture.py", "--res", "4096x2160"])
    assert hl._asks_alone(["capture.py", "--env-declare", "MC2_WIDTH=3840", "--env-declare", "MC2_HEIGHT=2160"]) and \
        hl._asks_alone(["x.py", "--width", "3840", "--height", "2160"]) and not hl._asks_alone(["x.py", "--width", "1920", "--height", "1080"])
    for argv in (["scripts/run_smoke.py"], ["scripts/run_player_path.py"], ["scripts/run_mp_loopback_proof.py"], ["some_new_tool.py"], ["capture.py", "--res", "2560x1440"]):
        assert not hl._asks_alone(argv), argv
    assert hl.plays_big({"MC2_CAPTURE_RES": "3840x2160"}) and hl.plays_big({"MC2_WIDTH": "4096", "MC2_HEIGHT": "2160"})
    assert not hl.plays_big({"MC2_WIDTH": "854", "MC2_HEIGHT": "480"}) and not hl.plays_big({}) and not hl.plays_big({"MC2_CAPTURE_RES": "big"})


def test_a_driver_reset_goes_back_to_one_game_with_an_alarm(monkeypatch, tmp_path):
    _one_visible_card(monkeypatch, tmp_path, "display games=2")
    said, log = [], []
    monkeypatch.setattr(hl, "_alarm", lambda name, detail: said.append((name, detail)))
    monkeypatch.setattr(hl, "_card_fault", lambda since: "")
    assert hl._may_share(log.append) and hl.slot_count() == 2 and not said
    monkeypatch.setattr(hl, "_card_fault", lambda since: "the graphics driver was reset (event Display 4101)")
    assert not hl._may_share(log.append)
    assert hl.slot_count() == 1 and hl.one_card_mode() == "display" and said[0][0] == "one_game_only" and "driver was reset" in log[0]


def test_the_event_log_is_read(monkeypatch):
    asked, answer = [], [""]
    monkeypatch.setattr(hl.sys, "platform", "win32")
    monkeypatch.setattr("subprocess.run", lambda cmd, **kw: asked.append(cmd) or SimpleNamespace(stdout=answer[0]))
    assert hl._card_fault(0) == "" and "1970-01-01" in asked[0][3]
    answer[0] = "<Event><System><Provider Name='Display'/><EventID Qualifiers='0'>4101</EventID></System></Event>"
    assert "driver was reset" in hl._card_fault(0)
    answer[0] = "<Event><System><Provider Name='Microsoft-Windows-Kernel-Power' Guid='{x}'/><EventID>41</EventID></System></Event>"
    assert "PC went down" in hl._card_fault(0)
