from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path

from tools.mc2x_import.fst import lzw_decomp

from .errors import ConvertError

__all__ = ["ConvertError", "FstEntry", "Mc1Fst", "normalise_name"]


@dataclass(frozen=True)
class FstEntry:
    name: str
    offset: int
    size: int
    real_size: int


def normalise_name(name: str) -> str:
    normalised = name.lower().replace("\\", "/")
    while True:
        if normalised.startswith("./"):
            normalised = normalised[2:]
        elif normalised.startswith("/"):
            normalised = normalised[1:]
        else:
            break
    return normalised


class Mc1Fst:
    _COUNT = struct.Struct("<I")
    _ENTRY = struct.Struct("<III250s")

    def __init__(self, data: bytes) -> None:
        data = bytes(data)
        if len(data) < 4:
            raise ConvertError("truncated MC1 FastFile: missing entry count")

        (count,) = self._COUNT.unpack_from(data, 0)
        if count * 262 + 4 > len(data):
            raise ConvertError(
                f"truncated MC1 FastFile entry table: count={count} requires "
                f"{count * 262 + 4} bytes, file has {len(data)} bytes"
            )

        entries: list[FstEntry] = []
        index: dict[str, FstEntry] = {}
        for i in range(count):
            offset, size, real_size, raw_name = self._ENTRY.unpack_from(
                data, 4 + 262 * i
            )
            name = normalise_name(
                raw_name.split(b"\x00", 1)[0].decode("latin-1")
            )
            entry = FstEntry(
                name=name, offset=offset, size=size, real_size=real_size
            )
            if offset + size > len(data):
                raise ConvertError(
                    f"entry {name!r} runs past end of file: "
                    f"offset={offset} size={size} len={len(data)}"
                )
            entries.append(entry)
            # On duplicate names the last entry wins.
            index[name] = entry

        self._data = data
        self._entries = entries
        self._index = index

    @classmethod
    def open(cls, path: Path) -> "Mc1Fst":
        return cls(Path(path).read_bytes())

    @property
    def entries(self) -> list[FstEntry]:
        return list(self._entries)

    def has(self, name: str) -> bool:
        return normalise_name(name) in self._index

    def read(self, name: str) -> bytes:
        entry = self._index[normalise_name(name)]

        if entry.offset + entry.size > len(self._data):
            raise ConvertError(
                f"entry {entry.name!r} runs past end of file: "
                f"offset={entry.offset} size={entry.size} len={len(self._data)}"
            )

        raw = self._data[entry.offset : entry.offset + entry.size]

        if entry.size == entry.real_size:
            return bytes(raw)

        decompressed = lzw_decomp(raw, entry.real_size)
        if len(decompressed) != entry.real_size:
            raise ConvertError(
                f"entry {entry.name!r} decompressed to "
                f"{len(decompressed)} bytes, expected {entry.real_size} bytes"
            )
        return bytes(decompressed)
