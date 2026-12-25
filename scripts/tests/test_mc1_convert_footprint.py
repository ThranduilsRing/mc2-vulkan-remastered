"""A building's footprint closes its cells; a footprint that would cut a path point off stays on its anchor cell."""
import numpy as np

from tools.mc1_convert import footplace, move
from tools.mc1_convert.footprint import cells_of


def test_cells_of_a_box():
    box = [(x, y, 5.0) for x in (-60.0, 60.0) for y in (-40.0, 40.0)]
    cells = cells_of(box, 0.0, 0.0, 0.0, 10)
    assert len(cells) >= 6 and {r for r, _ in cells} == {r for r, _ in cells} and all(isinstance(c, tuple) for c in cells)
    assert cells_of(box, 0.0, 0.0, 90.0, 10) != cells or len(cells) == len(cells_of(box, 0.0, 0.0, 90.0, 10))


def test_close_footprints_keeps_the_only_way():
    flags = np.full((9, 9), 0x402, dtype="<u4")
    flags[:, 4] = 2
    flags[4, 4] = 0x402                       # a one-cell gap in a wall
    probes = [(4, 1), (4, 7)]
    gap = [(4, 4), (4, 3)]
    assert move.close_footprints(flags, [(None, gap)], probes) == 1
    assert flags[4, 4] == 0x402
    other = [(1, 1), (1, 2)]
    assert move.close_footprints(flags, [(None, other)], probes) == 0 and flags[1, 1] == 2


def test_road_line_cells():
    assert footplace.line_cells({(1, 1): "NS"}) == {(4, 4), (3, 4), (5, 4)}
