"""Parser for MC1 ``.dat`` terrain files.

File layout (all integers are unsigned little-endian):

* Header: three ``u32`` values, ``(width, height, 1)``.
* Body: ``width * height`` pairs of ``(word, ov)``, in row-major order
  (``index = row * width + col``).

Word layout:

* bits 0-6: terrain class;
* bits 7-13: elevation level field (the actual level is this value + 1);
* bits 14-31: nine 2-bit sub-cells, in 3x3 row-major order starting at
  the north-west corner.  Values are 2 for water, 3 for ground and 0
  for off-map.

Overlay (``ov``) layout:

* bits 0-23: overlay type;
* bit 24: flag.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass

from .errors import ConvertError

__all__ = [
    "ConvertError",
    "DatMap",
    "DatVertex",
    "decode_word",
    "read_dat",
]




def decode_word(word: int) -> tuple[int, int, tuple[int, ...]]:
    """Decode a vertex word into ``(cls, level_field, sub)``.

    ``sub`` contains the nine 2-bit sub-cells in 3x3 row-major order:
    ``sub[0]`` is the north-west corner.
    """
    cls = word & 0x7F
    level_field = (word >> 7) & 0x7F
    sub = tuple((word >> (14 + 2 * k)) & 3 for k in range(9))
    return cls, level_field, sub


@dataclass(frozen=True)
class DatVertex:
    word: int
    ov: int
    cls: int
    level_field: int
    sub: tuple[int, ...]
    overlay_type: int
    flag24: bool

    @property
    def level(self) -> int:
        """MC1 elevation level of this vertex."""
        return self.level_field + 1

    @property
    def all_wet(self) -> bool:
        """Whether every sub-cell of this vertex is water (value 2)."""
        return all(value == 2 for value in self.sub)


@dataclass
class DatMap:
    width: int
    height: int
    vertices: list[DatVertex]

    def at(self, row: int, col: int) -> DatVertex:
        """Return the vertex at ``(row, col)`` in row-major order."""
        if not 0 <= row < self.height or not 0 <= col < self.width:
            raise IndexError(
                f"({row}, {col}) out of bounds for "
                f"{self.width}x{self.height} map"
            )
        return self.vertices[row * self.width + col]


_HEADER_STRUCT = struct.Struct("<III")
_PAIR_STRUCT = struct.Struct("<II")


def read_dat(data: bytes) -> DatMap:
    """Parse the contents of a ``.dat`` file.

    Raises:
        ConvertError: If the file is too short for its header or body,
            or if the header's third word is not 1.
    """
    if len(data) < _HEADER_STRUCT.size:
        raise ConvertError(
            f"short .dat file: expected at least {_HEADER_STRUCT.size} "
            f"bytes for header, got {len(data)}"
        )

    width, height, third = _HEADER_STRUCT.unpack_from(data, 0)
    if third != 1:
        raise ConvertError(
            f"invalid .dat header: third word must be 1, got {third}"
        )

    vertex_count = width * height
    expected_size = _HEADER_STRUCT.size + vertex_count * _PAIR_STRUCT.size
    if len(data) < expected_size:
        raise ConvertError(
            f"short .dat file: expected at least {expected_size} bytes "
            f"for {width}x{height} map, got {len(data)}"
        )

    vertices: list[DatVertex] = []
    offset = _HEADER_STRUCT.size
    for _ in range(vertex_count):
        word, ov = _PAIR_STRUCT.unpack_from(data, offset)
        offset += _PAIR_STRUCT.size
        cls, level_field, sub = decode_word(word)
        vertices.append(
            DatVertex(
                word=word,
                ov=ov,
                cls=cls,
                level_field=level_field,
                sub=sub,
                overlay_type=ov & 0xFFFFFF,
                flag24=bool((ov >> 24) & 1),
            )
        )

    return DatMap(width=width, height=height, vertices=vertices)
