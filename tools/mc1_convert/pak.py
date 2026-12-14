"""Reader for MechCommander 1 PacketFile containers.

All integers are little-endian unsigned 32-bit values.  The file starts
with ``PACKET_MAGIC`` and a ``first`` field.  The seek table follows the
two-word header and contains ``first // 4 - 2`` entries.  In each entry,
the top three bits are the storage type and the remaining bits are the
packet offset.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass

from .errors import ConvertError

__all__ = [
    "PACKET_MAGIC",
    "ST_RAW",
    "ST_EMPTY",
    "ConvertError",
    "Packet",
    "payloads",
    "read_packets",
]

PACKET_MAGIC = 0xFEEDFACE
ST_RAW = 0
ST_EMPTY = 7

_MAX_PACKETS = 1_000_000
_HEADER = struct.Struct("<II")
_ENTRY = struct.Struct("<I")
_HEADER_SIZE = 8
_ENTRY_SIZE = 4
_STORAGE_SHIFT = 29
_OFFSET_MASK = 0x1FFFFFFF


@dataclass(frozen=True)
class Packet:
    """One packet read from a PacketFile.

    ``data`` is the raw span for every non-empty storage type, including
    storage types unsupported by :func:`payloads`; it is ``b""`` for an
    empty packet.
    """

    index: int
    storage: int
    data: bytes


def read_packets(data: bytes) -> list[Packet]:
    """Parse PacketFile *data* into a list of packets.

    Empty packets (storage 7) always have ``data == b""``, whatever
    their span in the file.  Unsupported storage types are retained as
    raw packet bytes here; :func:`payloads` rejects them.

    Raises:
        ConvertError: If the magic is wrong, the packet count is out
            of range, the seek table is truncated, or a non-empty
            packet has an offset outside the file or decreases from
            the previous non-empty packet's offset.
    """
    if len(data) < _HEADER_SIZE:
        raise ConvertError(
            f"truncated PacketFile header: {len(data)} byte(s)"
        )

    magic, first = _HEADER.unpack_from(data, 0)
    if magic != PACKET_MAGIC:
        raise ConvertError(
            f"bad PacketFile magic 0x{magic:08X} "
            f"(expected 0x{PACKET_MAGIC:08X})"
        )

    num_packets = first // 4 - 2
    if num_packets < 0 or num_packets > _MAX_PACKETS:
        raise ConvertError(f"invalid PacketFile packet count: {num_packets}")

    seek_table_end = _HEADER_SIZE + num_packets * _ENTRY_SIZE
    if seek_table_end > len(data):
        raise ConvertError(
            f"truncated PacketFile seek table: {num_packets} packet(s) "
            f"need {seek_table_end} bytes, file has {len(data)}"
        )

    entries: list[tuple[int, int]] = []
    for index in range(num_packets):
        (entry,) = _ENTRY.unpack_from(
            data, _HEADER_SIZE + index * _ENTRY_SIZE
        )
        entries.append((entry >> _STORAGE_SHIFT, entry & _OFFSET_MASK))

    # Empty packets are ignored for offset validation: their offsets
    # may be duplicated or stale.
    previous_offset: int | None = None
    for index, (storage, offset) in enumerate(entries):
        if storage == ST_EMPTY:
            continue
        if offset > len(data):
            raise ConvertError(
                f"packet {index}: offset {offset} outside file "
                f"({len(data)} bytes)"
            )
        if previous_offset is not None and offset < previous_offset:
            raise ConvertError(
                f"packet {index}: offset {offset} decreases from "
                f"previous non-empty packet offset {previous_offset}"
            )
        previous_offset = offset

    # For each packet, find the offset of the next non-empty packet.
    next_nonempty_offsets = [len(data)] * num_packets
    next_offset = len(data)
    for index in range(num_packets - 1, -1, -1):
        next_nonempty_offsets[index] = next_offset
        if entries[index][0] != ST_EMPTY:
            next_offset = entries[index][1]

    packets: list[Packet] = []
    for index, (storage, offset) in enumerate(entries):
        if storage == ST_EMPTY:
            packet_data = b""
        else:
            end = next_nonempty_offsets[index]

            # The following entry is normally the boundary of this
            # packet.  Use it only when it is an empty packet whose
            # offset lies between this packet and the next non-empty
            # packet; otherwise, ignore the empty entry and let the
            # next non-empty packet (or EOF) bound this packet.
            if index + 1 < num_packets and entries[index + 1][0] == ST_EMPTY:
                candidate = entries[index + 1][1]
                if offset <= candidate <= end:
                    end = candidate

            packet_data = bytes(data[offset:end])

        packets.append(
            Packet(index=index, storage=storage, data=packet_data)
        )

    return packets


def payloads(data: bytes) -> list[bytes | None]:
    """Return the payload of every packet in PacketFile *data*.

    Raw packets yield their bytes and empty packets yield ``None``.

    Raises:
        ConvertError: If the PacketFile is malformed, or if a packet
            uses a storage type other than raw (0) or empty (7).
    """
    result: list[bytes | None] = []
    for packet in read_packets(data):
        if packet.storage == ST_EMPTY:
            result.append(None)
        elif packet.storage != ST_RAW:
            raise ConvertError(
                f"packet {packet.index}: unsupported storage {packet.storage}"
            )
        else:
            result.append(packet.data)
    return result
