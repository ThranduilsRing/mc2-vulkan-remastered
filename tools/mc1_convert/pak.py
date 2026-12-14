from dataclasses import dataclass


@dataclass(frozen=True)
class Packet:
    index: int
    storage: int     # entry >> 29
    data: bytes      # b"" for storage 7


PACKET_MAGIC = 0xFEEDFACE
ST_RAW = 0
ST_EMPTY = 7


def read_packets(data: bytes) -> list[Packet]:
    raise NotImplementedError


def payloads(data: bytes) -> list[bytes | None]:
    """None for empty packets; raises ConvertError on unsupported storage."""
    raise NotImplementedError
