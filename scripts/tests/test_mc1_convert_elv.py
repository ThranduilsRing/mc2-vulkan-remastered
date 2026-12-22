from __future__ import annotations

import os

import struct
import sys
from collections import Counter
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

import tools.mc1_convert.elv as elv
from tools.mc1_convert.elv import ElvMap, ElvVertex, read_elv

_VERTEX = struct.Struct("<4BHh")
SAMPLES_ROOT = Path(os.environ.get("MC1_SAMPLES", "A:/mc2-tmp/mc1-convert/samples"))
_SAMPLE_RELATIVE = Path("SAMPLES") / "terrain" / "m0101.elv"


def _find_sample() -> Path:
    return SAMPLES_ROOT / "terrain" / "m0101.elv"


def _packet(block_id: int) -> bytes:
    """One 20x20 block packet; elev is the block id, tile the local index."""
    return b"".join(
        _VERTEX.pack(block_id, 0, 0, 0, local_index, 0) for local_index in range(400)
    )


def test_synthetic_block_mapping(monkeypatch: pytest.MonkeyPatch) -> None:
    # Isolate block assembly from PacketFile parsing (covered by the sample
    # test below) by stubbing payloads() to return synthetic packets.
    packets = [_packet(block_id) for block_id in range(4)]
    monkeypatch.setattr(elv, "payloads", lambda data: packets)

    elv_map = read_elv(b"synthetic")

    assert elv_map.blocks_per_side == 2
    assert elv_map.side == 40
    assert len(elv_map.vertices) == 40 * 40
    assert elv_map.at(0, 0).elev == 0
    assert elv_map.at(0, 20).elev == 1
    assert elv_map.at(20, 0).elev == 2
    assert elv_map.at(39, 39).elev == 3
    # Intra-block row-major ordering and block boundaries.
    assert elv_map.at(0, 1).tile == 1
    assert elv_map.at(1, 0).tile == 20
    assert elv_map.at(19, 19).elev == 0
    assert elv_map.at(19, 20).elev == 1
    assert elv_map.at(20, 19).elev == 2
    assert elv_map.at(39, 39).tile == 399


def test_non_square_packet_count_raises(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(elv, "payloads", lambda data: [_packet(0)] * 3)
    with pytest.raises(elv.ConvertError):
        read_elv(b"bad")


def test_none_packet_raises(monkeypatch: pytest.MonkeyPatch) -> None:
    packets: list[bytes | None] = [_packet(0), None, _packet(2), _packet(3)]
    monkeypatch.setattr(elv, "payloads", lambda data: packets)
    with pytest.raises(elv.ConvertError):
        read_elv(b"bad")


def test_wrong_packet_length_raises(monkeypatch: pytest.MonkeyPatch) -> None:
    packets = [_packet(0), b"short", _packet(2), _packet(3)]
    monkeypatch.setattr(elv, "payloads", lambda data: packets)
    with pytest.raises(elv.ConvertError):
        read_elv(b"bad")


@pytest.fixture(scope="module")
def sample_map() -> ElvMap:
    sample = _find_sample()
    if not sample.is_file():
        pytest.skip(f"MC1 sample {sample} not extracted (set MC1_SAMPLES)")
    return read_elv(sample.read_bytes())


def test_sample_m0101(sample_map: ElvMap) -> None:
    assert sample_map.side == 120
    assert sample_map.blocks_per_side == 6
    assert len(sample_map.vertices) == 120 * 120
    assert sample_map.at(0, 0) == ElvVertex(2, 1, 1, 1, 79, 41)
    assert sample_map.at(0, 2) == ElvVertex(2, 43, 1, 1, 3388, 41)

    elevations = [vertex.elev for vertex in sample_map.vertices]
    assert min(elevations) == 1
    assert max(elevations) == 13

    terrain_counts = Counter(vertex.terrain for vertex in sample_map.vertices)
    assert terrain_counts[1] == 8640
    assert terrain_counts[42] == 2793
    assert terrain_counts[43] == 1916

    tile_counts = Counter(vertex.tile for vertex in sample_map.vertices)
    assert tile_counts[79] == 1254

    overlay_counts = Counter(vertex.overlay for vertex in sample_map.vertices)
    assert overlay_counts[41] == 12713
