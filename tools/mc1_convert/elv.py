from __future__ import annotations

import struct
from dataclasses import dataclass
from math import isqrt

from tools.mc1_convert.pak import payloads

from .errors import ConvertError

__all__ = ["ConvertError", "NO_OVERLAY", "ElvMap", "ElvVertex", "read_elv"]

NO_OVERLAY = 41
_VERTEX = struct.Struct("<4BHh")
_BLOCK = 20
_PACKET_SIZE = 400 * _VERTEX.size  # 400 vertices * 8 bytes = 3200 bytes


@dataclass(frozen=True)
class ElvVertex:
    """One 8-byte .elv vertex, struct "<4BHh".

    Field meaning, verified against the decoded tile art (lane 340):
    ``tile`` indexes TILES90.PAK (packets 0..4013, the ground tiles);
    ``overlay`` indexes the same PAK (overlay sprites 3330 and up) with 41, an
    empty packet, meaning "no overlay"; ``terrain`` is the terrain-type id
    (it tracks the .dat class minus one for most values); ``b2`` and ``b3``
    are 1 on every vertex of the 43 campaign maps.
    """

    elev: int
    terrain: int
    b2: int
    b3: int
    tile: int
    overlay: int

    @property
    def has_overlay(self) -> bool:
        return self.overlay != NO_OVERLAY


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
