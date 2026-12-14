"""Tests for tools.mc1_convert.pak."""

from __future__ import annotations

import os
import struct
import sys
import unittest
from pathlib import Path


def _repo_root() -> Path:
    for parent in Path(__file__).resolve().parents:
        if (parent / "tools" / "mc1_convert" / "pak.py").is_file():
            return parent
    return Path(__file__).resolve().parents[2]


SAMPLES_ROOT = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
REPO_ROOT = _repo_root()
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.mc1_convert.pak import (  # noqa: E402
    PACKET_MAGIC,
    ST_EMPTY,
    ST_RAW,
    ConvertError,
    payloads,
    read_packets,
)


def _synthetic_data() -> bytes:
    """Build the three-packet synthetic PacketFile described by the spec."""
    header = struct.pack("<II", PACKET_MAGIC, (3 + 2) * 4)
    seek_table = struct.pack(
        "<III",
        20,
        22 | 0xE0000000,
        22,
    )
    return header + seek_table + b"abxyz"


def _sample_path(filename: str) -> Path:
    path = SAMPLES_ROOT / "terrain" / filename
    if not path.is_file():
        raise unittest.SkipTest(f"MC1 sample missing: {path}")
    return path


class TestMc1ConvertPak(unittest.TestCase):
    def test_synthetic_payloads(self) -> None:
        data = _synthetic_data()

        self.assertEqual(payloads(data), [b"ab", None, b"xyz"])

        packets = read_packets(data)
        self.assertEqual(
            [packet.storage for packet in packets],
            [ST_RAW, ST_EMPTY, ST_RAW],
        )
        self.assertEqual(packets[1].data, b"")

    def test_bad_magic(self) -> None:
        data = bytearray(_synthetic_data())
        struct.pack_into("<I", data, 0, 0xDEADBEEF)

        for function in (read_packets, payloads):
            with self.subTest(function=function.__name__):
                with self.assertRaises(ConvertError):
                    function(bytes(data))

    def test_sample_m0101_elv(self) -> None:
        data = _sample_path("m0101.elv").read_bytes()

        self.assertEqual(len(data), 115352)
        self.assertEqual(struct.unpack_from("<I", data, 4)[0], 152)

        packets = read_packets(data)
        self.assertEqual(len(packets), 36)
        for packet in packets:
            with self.subTest(packet=packet.index):
                self.assertEqual(packet.storage, ST_RAW)
                self.assertEqual(len(packet.data), 3200)

    def test_sample_m0101_obj_nonempty_payload_indices(self) -> None:
        data = _sample_path("m0101.obj").read_bytes()
        result = payloads(data)

        indices = [
            index
            for index, payload in enumerate(result)
            if payload is not None and payload != b""
        ]

        self.assertEqual(
            indices,
            [7, 8, 9, 10, 13, 14, 15, 16, 17, 20, 21, 22, 23, 28, 32]  # plan listed 35: it is a raw zero-length tail packet (offset == file size),
        )


if __name__ == "__main__":
    unittest.main()
