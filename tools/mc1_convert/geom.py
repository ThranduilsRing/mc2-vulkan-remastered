CELL_WU = 128.0 / 3.0
TILE_WU = 128.0
PART_ID_BASE = 4096


def part_stride(map_cell_width: int) -> int:
    raise NotImplementedError


def vertex_of(block: int, vertex: int, blocks_per_side: int) -> tuple[int, int]:
    """(row, col)"""
    raise NotImplementedError


def anchor_cell(row: int, col: int) -> tuple[int, int]:
    """(3*row+1, 3*col+1)"""
    raise NotImplementedError


def terrain_part_id(cell_row: int, cell_col: int, map_cell_width: int) -> int:
    raise NotImplementedError


def cell_center_world(cell_row: int, cell_col: int, side_vertices: int) -> tuple[float, float]:
    raise NotImplementedError


def world_to_cell(x: float, y: float, side_vertices: int) -> tuple[int, int]:
    raise NotImplementedError


def world_to_vertex(x: float, y: float, side_vertices: int) -> tuple[int, int]:
    raise NotImplementedError
