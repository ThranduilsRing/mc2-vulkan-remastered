"""Read MechCommander 1 .obj object placements from PacketFile data."""

from __future__ import annotations

import struct
from dataclasses import dataclass

from .errors import ConvertError
from .pak import payloads

__all__ = ["ObjRecord", "read_obj", "records_at"]

_RECORD = struct.Struct("<hhhHBBB")


@dataclass(frozen=True)
class ObjRecord:
    obj_id: int
    pix_x: int
    pix_y: int
    vertex: int
    block: int
    zero: int
    damage: int
    packet: int


def read_obj(data: bytes) -> list[ObjRecord]:
    """Records in packet order, then file order. Empty packets (None or b"") hold none."""
    records: list[ObjRecord] = []
    for packet_index, payload in enumerate(payloads(data)):
        if not payload:
            continue
        if len(payload) % _RECORD.size:
            raise ConvertError(
                f"obj packet {packet_index} has length {len(payload)}, not a multiple of {_RECORD.size}"
            )
        for obj_id, pix_x, pix_y, vertex, block, zero, damage in _RECORD.iter_unpack(payload):
            records.append(ObjRecord(obj_id, pix_x, pix_y, vertex, block, zero, damage, packet_index))
    return records


def records_at(records: list[ObjRecord], block: int, vertex: int) -> list[ObjRecord]:
    """Records at the given block/vertex, in original order."""
    return [r for r in records if r.block == block and r.vertex == vertex]
