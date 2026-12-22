"""Tests for the Desperate Measures campaign wiring (tools.mc1_convert.campaign / extend_stand_ins)."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[2]
if str(_REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(_REPO_ROOT))

from tools.mc1_convert.campaign import campaign_stems
from tools.mc1_convert.extend_stand_ins import extend

MC1 = Path("A:/Games/MechCommander")


class _Pkt:
    def __init__(self, data: bytes) -> None:
        self.data = data


class TestExtend(unittest.TestCase):
    def _table(self) -> dict:
        return {"objects": {"1": 10, "2": 11}, "object_names": {"1": ["tree_a1", 0], "2": ["hut", 0]}}

    def test_same_base_name_reuses_type(self) -> None:
        packets = [_Pkt(b""), _Pkt(b""), _Pkt(b""), _Pkt(b'Name = "tree_a1_2"\r\nObjectTypeNum = 0')]
        table = self._table()
        self.assertEqual(extend(table, packets, {1, 3}), [3])
        self.assertEqual(table["objects"]["3"], 10)

    def test_same_class_pool_and_skips_mines(self) -> None:
        zzz = _Pkt(b'Name = "zzz"\r\nObjectTypeNum = 0')
        mine = _Pkt(b'Name = "mine"\r\nObjectTypeNum = 13')
        packets = [_Pkt(b"")] * 4 + [zzz, mine]
        table = self._table()
        self.assertEqual(extend(table, packets, {4, 5}), [4])
        self.assertIn(table["objects"]["4"], (10, 11))


class TestDmCampaign(unittest.TestCase):
    def test_play_order_and_stems(self) -> None:
        if not MC1.is_dir():
            raise unittest.SkipTest("MC1 DM install missing")
        stems = campaign_stems(MC1, "dm")
        self.assertEqual(len(stems), 12)
        self.assertEqual(stems[0], ("mc1dm_01", "mcx0101"))
        self.assertEqual(stems[-1], ("mc1dm_12", "mcx0304"))


if __name__ == "__main__":
    unittest.main()
