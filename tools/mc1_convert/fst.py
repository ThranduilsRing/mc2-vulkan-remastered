from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class FstEntry:
    name: str        # normalised: lower-case, '/' separators
    offset: int
    size: int        # stored bytes
    real_size: int   # decompressed bytes


class Mc1Fst:
    def __init__(self, data: bytes) -> None:
        raise NotImplementedError

    @classmethod
    def open(cls, path: Path) -> "Mc1Fst":
        raise NotImplementedError

    @property
    def entries(self) -> list[FstEntry]:
        raise NotImplementedError

    def has(self, name: str) -> bool:
        raise NotImplementedError

    def read(self, name: str) -> bytes:
        raise NotImplementedError


def normalise_name(name: str) -> str:
    raise NotImplementedError
