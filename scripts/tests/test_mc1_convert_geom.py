"""Tests for tools.mc1_convert.geom."""

import sys
from pathlib import Path

import pytest

_REPO_ROOT = Path(__file__).resolve().parents[2]
if str(_REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(_REPO_ROOT))

from tools.mc1_convert.geom import (
    CELL_WU,
    PART_ID_BASE,
    TILE_WU,
    ConvertError,
    anchor_cell,
    cell_center_world,
    part_stride,
    terrain_part_id,
    vertex_of,
    world_to_cell,
    world_to_vertex,
)

BPS = 6
SIDE = 120
MAP_CELL_WIDTH = 360


def test_constants():
    assert CELL_WU == pytest.approx(128.0 / 3.0)
    assert TILE_WU == 128.0
    assert PART_ID_BASE == 4096


def test_vertex_anchor_and_part_id_first_case():
    assert vertex_of(15, 183, 6) == (49, 63)
    assert anchor_cell(49, 63) == (148, 190)
    assert terrain_part_id(148, 190, 360) == 110846


def test_vertex_anchor_and_part_id_second_case():
    assert vertex_of(15, 162, 6) == (48, 62)
    assert anchor_cell(48, 62) == (145, 187)
    assert terrain_part_id(145, 187, 360) == 108683


def test_terrain_part_id_wrong_order_regression_guard():
    # Swapping row/col must give this (wrong-for-anchor) value; keeping
    # this test guards against accidentally transposing the indices.
    assert terrain_part_id(190, 148, 360) == 141044


def test_cell_center_world_and_world_to_cell_round_trip():
    assert cell_center_world(148, 190, 120) == pytest.approx((448.0, 1344.0))
    assert world_to_cell(448.0, 1344.0, 120) == (148, 190)


@pytest.mark.parametrize(
    "cell_row,cell_col",
    [(0, 0), (148, 190), (359, 359)],
)
def test_world_to_cell_inverts_cell_center_world(cell_row, cell_col):
    x, y = cell_center_world(cell_row, cell_col, SIDE)
    assert world_to_cell(x, y, SIDE) == (cell_row, cell_col)


def test_world_to_vertex():
    assert world_to_vertex(-3450, 2900, 120) == (37, 33)


def test_part_stride():
    assert part_stride(360) == 720
    assert part_stride(719) == 720
    assert part_stride(720) == 720
    assert part_stride(900) == 900


def test_vertex_of_bounds():
    assert vertex_of(0, 0, 6) == (0, 0)
    assert vertex_of(35, 399, 6) == (119, 119)
    assert anchor_cell(0, 0) == (1, 1)


def test_vertex_of_block_out_of_range_raises():
    with pytest.raises(ConvertError):
        vertex_of(36, 0, 6)


def test_vertex_at_or_above_400_raises():
    with pytest.raises(ConvertError):
        vertex_of(0, 400, 6)


@pytest.mark.parametrize(
    "block,vertex,bps",
    [(-1, 0, 6), (0, -1, 6), (0, 0, -6), (0, 0, 0)],
)
def test_vertex_of_negative_inputs_raise(block, vertex, bps):
    with pytest.raises(ConvertError):
        vertex_of(block, vertex, bps)


def test_anchor_cell_negative_inputs_raise():
    with pytest.raises(ConvertError):
        anchor_cell(-1, 0)
    with pytest.raises(ConvertError):
        anchor_cell(0, -1)


def test_terrain_part_id_negative_inputs_raise():
    with pytest.raises(ConvertError):
        terrain_part_id(-1, 0, MAP_CELL_WIDTH)
    with pytest.raises(ConvertError):
        terrain_part_id(0, -1, MAP_CELL_WIDTH)
    with pytest.raises(ConvertError):
        terrain_part_id(0, 0, -1)


def test_part_stride_negative_input_raises():
    with pytest.raises(ConvertError):
        part_stride(-1)


def test_cell_center_world_negative_inputs_raise():
    with pytest.raises(ConvertError):
        cell_center_world(-1, 0, SIDE)
    with pytest.raises(ConvertError):
        cell_center_world(0, -1, SIDE)
    with pytest.raises(ConvertError):
        cell_center_world(0, 0, -SIDE)


def test_world_conversions_nonpositive_side_raises():
    with pytest.raises(ConvertError):
        world_to_cell(0.0, 0.0, 0)
    with pytest.raises(ConvertError):
        world_to_vertex(0.0, 0.0, -1)
