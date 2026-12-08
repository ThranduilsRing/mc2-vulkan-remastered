"""The RTX 2070 SUPER is THE lane game GPU and has its own lease slot, separate from the owner's XTX (owner 12-08).

Before: GPU_ONE_CARD=display cut the slot list to ONE slot, so the 2070 and the XTX shared slot 0 (eligible_slots('2070') -> [0]);
two lane games both read the GPU as free, and a lane with no device named could land on the owner's XTX."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from smoke_lib import host_lease as hl


def _host(monkeypatch, tmp_path, split, one_card):
    """The live host shape: GPU_SPLIT file, GPU_ONE_CARD switch, no runtime XTX pair, not a private test lease."""
    monkeypatch.delenv("MC2_TEST_NO_ONE_CARD", raising=False)
    monkeypatch.delenv("MC2_LANE_DEFAULT_GPU", raising=False)
    monkeypatch.delenv("MC2_VK_DEVICE", raising=False)
    monkeypatch.delenv("MC2_HARNESS_GPU", raising=False)
    monkeypatch.setattr(hl, "redirected", lambda: False)
    monkeypatch.setattr(hl, "runtime_lane_adapter", lambda: None)
    (tmp_path / "GPU_SPLIT").write_text(split, encoding="utf-8")
    monkeypatch.setattr(hl, "GPU_SPLIT_PATH", tmp_path / "GPU_SPLIT")
    (tmp_path / "GPU_ONE_CARD").write_text(one_card, encoding="utf-8")
    monkeypatch.setattr(hl, "ONE_CARD_PATH", tmp_path / "GPU_ONE_CARD")


def test_one_card_switch_keeps_the_2070_slot(monkeypatch, tmp_path):
    _host(monkeypatch, tmp_path, "slot0=AMD\nslot1=NVIDIA\n", "display")
    assert hl.lane_devices() == ("AMD", "NVIDIA")
    assert hl.slot_count() == 2


def test_one_card_switch_still_caps_the_xtx_to_one_slot(monkeypatch, tmp_path):
    _host(monkeypatch, tmp_path, "slot0=AMD\nslot1=AMD\n", "display")
    assert hl.lane_devices() == ("AMD",)
    _host(monkeypatch, tmp_path, "slot0=NVIDIA\nslot1=AMD\n", "lane")
    assert hl.lane_devices() == ("NVIDIA", "AMD")


def test_2070_and_xtx_requests_pick_different_slots(monkeypatch, tmp_path):
    _host(monkeypatch, tmp_path, "slot0=AMD\nslot1=NVIDIA\n", "display")
    for forced in ("2070", "NVIDIA", "RTX 2070 SUPER", "nvidia@00000000-0000-0000-0000-000000000000"):
        assert hl.eligible_slots(forced) == [1], forced
    for forced in ("xtx", "AMD"):
        assert hl.eligible_slots(forced) == [0], forced
    assert hl.slot_path(1) != hl.slot_path(0)          # its own lease file: a lane on the 2070 never blocks on the XTX's file


def test_a_lane_that_names_no_gpu_takes_the_2070_never_the_xtx(monkeypatch, tmp_path):
    _host(monkeypatch, tmp_path, "slot0=AMD\nslot1=NVIDIA\n", "display")
    assert hl.default_lane_device() == "NVIDIA"
    assert hl.eligible_slots(None) == [1]
    monkeypatch.setenv("MC2_LANE_DEFAULT_GPU", "any")   # a gate/proof that must see every card
    assert hl.eligible_slots(None) == [0, 1]


def test_hosts_without_a_2070_slot_and_private_leases_are_unchanged(monkeypatch, tmp_path):
    _host(monkeypatch, tmp_path, "slot0=AMD\nslot1=AMD\n", "")
    assert hl.default_lane_device() is None and hl.eligible_slots(None) == [0, 1]
    _host(monkeypatch, tmp_path, "slot0=AMD\nslot1=NVIDIA\n", "")
    monkeypatch.setattr(hl, "redirected", lambda: True)   # a private test lease: no live-host policy
    assert hl.default_lane_device() is None
