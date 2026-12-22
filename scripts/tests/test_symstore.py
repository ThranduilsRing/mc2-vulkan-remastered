#!/usr/bin/env python3
"""tools/symstore.py: PDB/PE identity keys, the archive layout and the stale-pdb refusal, on synthetic MSF and PE files.

Run: py -3 -m pytest scripts/tests/test_symstore.py -v
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import symstore  # noqa: E402

GUID = bytes(range(1, 17))
KEY = symstore.key_str(GUID, 3)


def make_pdb(path, guid=GUID, age=3, bsize=4096):
    """Smallest MSF 7 file with a directory of 2 streams; stream 1 is the PDB info stream (version, signature, age, guid)."""
    info = struct.pack("<III", 20000404, 1, age) + guid
    directory = struct.pack("<I", 2) + struct.pack("<II", 0, len(info)) + struct.pack("<I", 4)  # stream 1 -> block 4
    blocks = [bytes(bsize)] * 5
    blocks[3] = directory.ljust(bsize, b"\0")      # block 3: the directory
    blocks[2] = struct.pack("<I", 3).ljust(bsize, b"\0")  # block 2: the directory block map
    blocks[4] = info.ljust(bsize, b"\0")
    head = (b"Microsoft C/C++ MSF 7.00\r\n\x1aDS" + bytes(3) + struct.pack("<IIIIII", bsize, 1, 5, len(directory), 0, 2)).ljust(bsize, b"\0")
    blocks[0] = head
    Path(path).write_bytes(b"".join(blocks))


def make_exe(path, guid=GUID, age=3, pdb_name="mc2.pdb"):
    """Minimal PE32+ with one section holding the debug directory and an RSDS record."""
    rsds = b"RSDS" + guid + struct.pack("<I", age) + pdb_name.encode() + b"\0"
    dbg_off = 0x400
    entry = struct.pack("<IIHHIIII", 0, 0x1234, 0, 0, 2, len(rsds), 0x1000 + 28, dbg_off + 28)
    sec = (entry + rsds).ljust(0x200, b"\0")
    opt = bytearray(240)
    struct.pack_into("<H", opt, 0, 0x20B)
    struct.pack_into("<I", opt, 56, 0x2000)
    struct.pack_into("<II", opt, 112 + 6 * 8, 0x1000, 28)
    coff = struct.pack("<HHIIIHH", 0x8664, 1, 0x5F000000, 0, 0, 240, 0x22)
    section = struct.pack("<8sIIIIIIHHI", b".rdata", 0x200, 0x1000, 0x200, dbg_off, 0, 0, 0, 0, 0x40000040)
    head = bytearray(0x400)
    head[0:2] = b"MZ"
    struct.pack_into("<I", head, 0x3C, 0x80)
    head[0x80:0x84] = b"PE" + bytes(2)
    head[0x84:0x84 + 20] = coff
    head[0x98:0x98 + 240] = opt
    head[0x98 + 240:0x98 + 240 + 40] = section
    Path(path).write_bytes(bytes(head) + sec)


def test_key_is_guid_then_age_in_symstore_order():
    assert symstore.key_str(bytes.fromhex("04030201" "0605" "0807" "090A0B0C0D0E0F10"), 0x1F) == "010203040506070809 0A0B0C0D0E0F101F".replace(" ", "")


def test_pdb_and_exe_identity_agree(tmp_path):
    make_pdb(tmp_path / "a.pdb")
    make_exe(tmp_path / "a.exe")
    assert symstore.key_str(*symstore.pdb_id(str(tmp_path / "a.pdb"))) == KEY
    ts, size, guid, age, name = symstore.pe_info(str(tmp_path / "a.exe"))
    assert (guid, age, name, size) == (GUID, 3, "mc2.pdb", 0x2000) and ts == 0x5F000000


def test_archive_layout_is_idempotent_and_pins(tmp_path):
    make_pdb(tmp_path / "mc2.pdb")
    make_exe(tmp_path / "mc2.exe")
    root = tmp_path / "store"
    symstore.archive(str(tmp_path / "mc2.exe"), str(tmp_path / "mc2.pdb"), str(root), sha="abc")
    symstore.archive(str(tmp_path / "mc2.exe"), str(tmp_path / "mc2.pdb"), str(root), sha="abc", pin=True)
    assert (root / "mc2.pdb" / KEY / "mc2.pdb").is_file()
    assert (root / "mc2.exe" / ("5F000000" + "2000") / "mc2.exe").is_file()
    import json
    rec = json.loads((root / "_index" / (KEY + ".json")).read_text())
    assert rec["sha"] == "abc" and rec["pinned"] is True


def test_archive_refuses_a_pdb_from_another_link(tmp_path):
    make_pdb(tmp_path / "mc2.pdb", age=9)
    make_exe(tmp_path / "mc2.exe")
    with pytest.raises(SystemExit, match="stale PDB"):
        symstore.archive(str(tmp_path / "mc2.exe"), str(tmp_path / "mc2.pdb"), str(tmp_path / "store"))


def test_prune_drops_only_old_unpinned_entries(tmp_path):
    import json
    root = tmp_path / "store"
    for key, pinned, archived in (("OLD1", False, 1), ("PIN1", True, 1), ("NEW1", False, 4_000_000_000)):
        (root / "mc2.pdb" / key).mkdir(parents=True)
        (root / "_index").mkdir(exist_ok=True)
        (root / "_index" / (key + ".json")).write_text(json.dumps({"key": key, "pdb": "mc2.pdb", "pinned": pinned, "archived": archived}))
    symstore.prune(str(root), 21)
    assert sorted(p.name for p in (root / "mc2.pdb").iterdir()) == ["NEW1", "PIN1"]


def _mem_dump(ranges):
    d = symstore.Dump.__new__(symstore.Dump)
    d.d = b"".join(b for _s, b in ranges)
    d.mem = []
    rva = 0
    for start, b in ranges:
        d.mem.append((start, rva, len(b)))
        rva += len(b)
    return d


def test_read_upto_returns_short_stack_instead_of_none():
    d = _mem_dump([(0x1000, bytes(range(64)))])
    got = d.read_upto(0x1010, 0x2000)
    assert got == bytes(range(0x10, 64))


def test_read_upto_follows_adjacent_ranges_and_stops_at_a_gap():
    d = _mem_dump([(0x1000, b"A" * 16), (0x1010, b"B" * 16), (0x2000, b"C" * 16)])
    assert d.read_upto(0x1008, 0x100) == b"A" * 8 + b"B" * 16
    assert d.read_upto(0x3000, 8) == b""
