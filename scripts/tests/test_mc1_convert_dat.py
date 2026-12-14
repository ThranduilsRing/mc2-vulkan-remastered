"""Tests for ``tools.mc1_convert.dat``."""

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

from tools.mc1_convert.dat import DatMap, DatVertex, decode_word, read_dat  # noqa: E402

from tools.mc1_convert.errors import ConvertError  # noqa: E402


SAMPLES_ROOT = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))


def _find_sample(filename: str) -> Path:
    return SAMPLES_ROOT / "terrain" / filename


@pytest.fixture(scope="module")
def dat_path() -> Path:
    path = _find_sample("m0101.dat")
    if not path.exists():
        pytest.skip(f"sample file not found: {path}")
    return path


@pytest.fixture(scope="module")
def dat_map(dat_path: Path) -> DatMap:
    return read_dat(dat_path.read_bytes())


def test_decode_word() -> None:
    assert decode_word(0xAAAA802B) == (43, 0, (2,) * 9)
    assert decode_word(0xFFFFC102) == (2, 2, (3,) * 9)
    assert decode_word(128) == (0, 1, (0,) * 9)


def test_dat_vertex_properties() -> None:
    vertex = DatVertex(
        word=0xAAAA802B,
        ov=0,
        cls=43,
        level_field=0,
        sub=(2,) * 9,
        overlay_type=0,
        flag24=False,
    )
    assert vertex.level == 1
    assert vertex.all_wet

    mixed = DatVertex(
        word=0,
        ov=0,
        cls=0,
        level_field=4,
        sub=(2,) * 8 + (3,),
        overlay_type=0,
        flag24=False,
    )
    assert mixed.level == 5
    assert not mixed.all_wet


def _make_dat(
    width: int,
    height: int,
    pairs: list[tuple[int, int]],
    third_word: int = 1,
) -> bytes:
    data = bytearray(struct.pack("<III", width, height, third_word))
    for word, ov in pairs:
        data += struct.pack("<II", word, ov)
    return bytes(data)


def test_read_dat_short_file() -> None:
    with pytest.raises(ConvertError):
        read_dat(b"")

    with pytest.raises(ConvertError):
        read_dat(struct.pack("<III", 2, 2, 1) + b"\x00" * 8)


def test_read_dat_accepts_any_third_header_word() -> None:
    # MIS0204/0303/0503/0505 carry 4, 7, 13, 2 here; the body length is the real check
    for word in (2, 4, 7, 13):
        assert read_dat(_make_dat(1, 1, [(0, 0)], third_word=word)).width == 1


def test_read_dat_decodes_overlay() -> None:
    data = _make_dat(
        2,
        1,
        [
            (0, 0x01ABCDEF),
            (0, 0xFE000002),
        ],
    )
    result = read_dat(data)

    assert result.vertices[0].ov == 0x01ABCDEF
    assert result.vertices[0].overlay_type == 0xABCDEF
    assert result.vertices[0].flag24
    assert result.vertices[1].ov == 0xFE000002
    assert result.vertices[1].overlay_type == 2
    assert not result.vertices[1].flag24


def test_dat_map_at_uses_row_major_index() -> None:
    data = _make_dat(
        2,
        2,
        [
            (10, 0),
            (11, 0),
            (12, 0),
            (13, 0),
        ],
    )
    result = read_dat(data)

    assert result.at(0, 0).word == 10
    assert result.at(0, 1).word == 11
    assert result.at(1, 0).word == 12
    assert result.at(1, 1).word == 13


def test_sample_header(dat_map: DatMap) -> None:
    assert dat_map.width == 120
    assert dat_map.height == 120
    assert dat_map.vertices[0].word == 128
    assert dat_map.vertices[0].ov == 0


def test_sample_all_wet_count(dat_map: DatMap) -> None:
    assert sum(v.all_wet for v in dat_map.vertices) == 2126


def test_sample_all_wet_levels(dat_map: DatMap) -> None:
    assert Counter(
        v.level for v in dat_map.vertices if v.all_wet
    ) == {1: 1942, 4: 81, 2: 59, 6: 26, 3: 10, 9: 4, 5: 4}


def test_sample_all_wet_cls_43(dat_map: DatMap) -> None:
    assert (
        sum(1 for v in dat_map.vertices if v.all_wet and v.cls == 43)
        == 1946
    )


def test_sample_word_count(dat_map: DatMap) -> None:
    assert (
        sum(1 for v in dat_map.vertices if v.word == 0xAAAA802B)
        == 1942
    )


def test_sample_ground_sub_cells(dat_map: DatMap) -> None:
    assert (
        sum(v.sub.count(3) for v in dat_map.vertices)
        == 32657
    )


def test_sample_bit13_of_every_word_is_zero(dat_map: DatMap) -> None:
    assert all(((v.word >> 13) & 1) == 0 for v in dat_map.vertices)
    assert all(v.level_field < 64 for v in dat_map.vertices)


def test_sample_elv_levels_match_dat_levels(dat_map: DatMap) -> None:
    elv_path = _find_sample("m0101.elv")
    if not elv_path.exists():
        pytest.skip(f"sample file not found: {elv_path}")

    from tools.mc1_convert.elv import read_elv

    elv_map = read_elv(elv_path.read_bytes())

    for row in range(dat_map.height):
        for col in range(dat_map.width):
            dat_vertex = dat_map.at(row, col)
            if dat_vertex.cls != 0:
                assert elv_map.at(row, col).elev == dat_vertex.level
