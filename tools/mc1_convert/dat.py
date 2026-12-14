from dataclasses import dataclass


@dataclass(frozen=True)
class DatVertex:
    word: int
    ov: int
    cls: int
    level_field: int
    sub: tuple[int, ...]   # 9 values, row-major 3x3, sub[0] = north-west
    overlay_type: int
    flag24: bool

    @property
    def level(self) -> int:
        return self.level_field + 1

    @property
    def all_wet(self) -> bool:
        return all(s == 2 for s in self.sub)


def decode_word(word: int) -> tuple[int, int, tuple[int, ...]]:
    """(cls, level_field, sub)."""
    raise NotImplementedError


@dataclass
class DatMap:
    width: int
    height: int
    vertices: list[DatVertex]

    def at(self, row: int, col: int) -> DatVertex:
        raise NotImplementedError


def read_dat(data: bytes) -> DatMap:
    raise NotImplementedError
