from __future__ import annotations

import struct
from dataclasses import dataclass
from math import isqrt

from tools.mc1_convert.pak import payloads

from .errors import ConvertError

__all__ = ["ConvertError", "ElvMap", "ElvVertex", "read_elv"]

_VERTEX = struct.Struct("<4BHh")
_BLOCK = 20
_PACKET_SIZE = 400 * _VERTEX.size  # 400 vertices * 8 bytes = 3200 bytes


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
    side: int
    blocks_per_side: int
    vertices: list[ElvVertex]

    def at(self, row: int, col: int) -> ElvVertex:
        if not (0 <= row < self.side) or not (0 <= col < self.side):
            raise IndexError(
                f"vertex out of bounds: row={row}, col={col}, side={self.side}"
            )
        return self.vertices[row * self.side + col]


def read_elv(data: bytes) -> ElvMap:
    """Read an .elv PacketFile into a row-major list of vertices."""
    packets = payloads(data)
    count = len(packets)
    blocks_per_side = isqrt(count)
    if blocks_per_side == 0 or blocks_per_side * blocks_per_side != count:
        raise ConvertError(
            f"ELV packet count must be a perfect square, got {count}"
        )

    side = _BLOCK * blocks_per_side
    vertices: list[ElvVertex] = [ElvVertex(0, 0, 0, 0, 0, 0)] * (side * side)

    for block_id, packet in enumerate(packets):
        if packet is None:
            raise ConvertError(f"ELV packet {block_id} is None")
        if len(packet) != _PACKET_SIZE:
            raise ConvertError(
                f"ELV packet {block_id} has {len(packet)} bytes, "
                f"expected {_PACKET_SIZE}"
            )

        base_row = _BLOCK * (block_id // blocks_per_side)
        base_col = _BLOCK * (block_id % blocks_per_side)

        for local_index, fields in enumerate(_VERTEX.iter_unpack(packet)):
            local_row, local_col = divmod(local_index, _BLOCK)
            row = base_row + local_row
            col = base_col + local_col
            vertices[row * side + col] = ElvVertex(*fields)

    return ElvMap(side=side, blocks_per_side=blocks_per_side, vertices=vertices)
