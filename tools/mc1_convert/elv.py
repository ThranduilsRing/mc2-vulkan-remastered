from dataclasses import dataclass


@dataclass(frozen=True)
class ElvVertex:
    elev: int
    mask: int
    b2: int
    b3: int
    tile: int
    overlay: int


@dataclass
class ElvMap:
    side: int                      # vertices per side (blocks_per_side * 20)
    blocks_per_side: int
    vertices: list[ElvVertex]      # row-major, index = row*side + col

    def at(self, row: int, col: int) -> ElvVertex:
        raise NotImplementedError


def read_elv(data: bytes) -> ElvMap:
    raise NotImplementedError
