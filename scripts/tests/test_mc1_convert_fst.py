from __future__ import annotations

import os
import struct
from pathlib import Path

import pytest

from tools.mc1_convert.fst import (
    ConvertError,
    FstEntry,
    Mc1Fst,
    normalise_name,
)


def _build_fst(specs: list[tuple[str, bytes]]) -> bytes:
    header_size = 4 + 262 * len(specs)
    offset = header_size
    packed_entries: list[bytes] = []
    payload = bytearray()

    for name, data_bytes in specs:
        packed_entries.append(
            struct.pack(
                "<III250s",
                offset,
                len(data_bytes),
                len(data_bytes),
                name.encode("latin-1"),
            )
        )
        payload.extend(data_bytes)
        offset += len(data_bytes)

    return (
        struct.pack("<I", len(specs))
        + b"".join(packed_entries)
        + bytes(payload)
    )


def test_normalise_name() -> None:
    assert normalise_name(r"data\A.TXT") == "data/a.txt"
    assert normalise_name("DATA/A.TXT") == "data/a.txt"
    assert normalise_name(r"./DATA\A.TXT") == "data/a.txt"
    assert normalise_name("/data/A.TXT") == "data/a.txt"
    assert normalise_name(r"/./data\A.TXT") == "data/a.txt"


def test_synthetic_stored_and_empty_entries() -> None:
    data = _build_fst(
        [
            (r"data\A.TXT", b"hello"),
            (r"data\b.bin", b""),
        ]
    )
    fst = Mc1Fst(data)

    assert fst.entries[0].name == "data/a.txt"
    assert fst.entries[1].name == "data/b.bin"
    assert fst.read("DATA/a.txt") == b"hello"
    assert fst.read(r"data\A.txt") == b"hello"
    assert fst.has("data/b.bin") is True
    assert fst.has("DATA/B.BIN") is True
    assert fst.read("data/b.bin") == b""


def test_synthetic_missing_name() -> None:
    fst = Mc1Fst(_build_fst([(r"data\A.TXT", b"hello")]))

    assert fst.has("data/missing.txt") is False
    with pytest.raises(KeyError):
        fst.read("data/missing.txt")


def test_synthetic_duplicate_name_last_wins() -> None:
    fst = Mc1Fst(
        _build_fst(
            [
                (r"data\a.txt", b"first"),
                (r"DATA\A.TXT", b"second"),
            ]
        )
    )

    assert fst.read("data/a.txt") == b"second"


def test_truncated_table_raises_convert_error() -> None:
    data = _build_fst(
        [
            (r"data\A.TXT", b"hello"),
            (r"data\b.bin", b""),
        ]
    )

    with pytest.raises(ConvertError):
        Mc1Fst(data[: 4 + 262])

    with pytest.raises(ConvertError):
        Mc1Fst(b"")


def _find_mc1_dir() -> Path | None:
    candidates: list[Path] = []

    for env_name in ("MC1_INSTALL", "MC1_PATH", "MC1_DIR", "MC1"):
        env_dir = os.environ.get(env_name)
        if env_dir:
            candidates.append(Path(env_dir))

    for parent in Path(__file__).resolve().parents:
        candidates.append(parent / "MC1")
        candidates.append(parent / "mc1")

    candidates.append(Path("A:/Games/MechCommander"))
    candidates.append(Path.cwd() / "MC1")
    candidates.append(Path.cwd() / "mc1")

    for candidate in candidates:
        if (candidate / "MISSION.FST").is_file():
            return candidate
    return None


@pytest.fixture(scope="module")
def mc1_dir() -> Path:
    found = _find_mc1_dir()
    if found is None:
        pytest.skip("MC1 sample data not found")
    return found


def test_sample_mission_fst(mc1_dir: Path) -> None:
    fst = Mc1Fst.open(mc1_dir / "MISSION.FST")

    assert len(fst.entries) == 2144
    assert fst.entries[0] == FstEntry(
        "data/missions/123_2act.abi", 561732, 69, 133
    )
    assert len(fst.read("data/missions/1_1var.abi")) == 689

    init_data = fst.read("data/missions/1_1init.abi")
    assert len(init_data) == 2258
    assert "getterrainobjectpartid(15,183)" in init_data.decode("latin-1")


def test_sample_terrain_fst(mc1_dir: Path) -> None:
    fst = Mc1Fst.open(mc1_dir / "TERRAIN.FST")

    assert len(fst.entries) == 766
    assert fst.entries[0] == FstEntry(
        "data/terrain/achilles.bdg", 200696, 6626, 32228
    )
