from dataclasses import dataclass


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
    raise NotImplementedError


def records_at(records: list[ObjRecord], block: int, vertex: int) -> list[ObjRecord]:
    raise NotImplementedError
