"""Tests for tools.mc1_convert.obj."""

from __future__ import annotations

import os

import sys
import unittest
from collections import Counter
from pathlib import Path


def _find_repo_root() -> Path:
    here = Path(__file__).resolve()
    for parent in here.parents:
        if (parent / "SAMPLES" / "terrain").is_dir():
            return parent
    return here.parents[2]


REPO_ROOT = _find_repo_root()
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

SAMPLES = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))

from tools.mc1_convert.obj import read_obj, records_at  # noqa: E402


class ObjTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        if not (SAMPLES / "terrain" / "m0101.obj").is_file():
            raise unittest.SkipTest(f"MC1 samples missing: {SAMPLES}")
        cls.m0101 = read_obj((SAMPLES / "terrain" / "m0101.obj").read_bytes())
        cls.achilles = read_obj(
            (SAMPLES / "terrain" / "Achilles.obj").read_bytes()
        )

    def test_m0101_record_count_and_distinct_ids(self) -> None:
        self.assertEqual(len(self.m0101), 1250)
        self.assertEqual(len({r.obj_id for r in self.m0101}), 80)

    def test_m0101_first_record(self) -> None:
        first = self.m0101[0]
        self.assertEqual(first.obj_id, 224)
        self.assertEqual(first.pix_x, -86)
        self.assertEqual(first.pix_y, 68)
        self.assertEqual(first.vertex, 395)
        self.assertEqual(first.block, 7)

    def test_m0101_damage_counts(self) -> None:
        self.assertEqual(
            Counter(r.damage for r in self.m0101),
            {0: 1240, 32: 10},
        )

    def test_m0101_most_common_ids(self) -> None:
        self.assertEqual(
            Counter(r.obj_id for r in self.m0101).most_common(5),
            [(212, 267), (208, 171), (216, 170), (224, 101), (228, 99)],
        )

    def test_m0101_records_at(self) -> None:
        recs = self.m0101
        self.assertEqual(
            sorted(r.obj_id for r in records_at(recs, 15, 162)),
            [269, 488],
        )
        self.assertEqual(records_at(recs, 15, 183)[0].obj_id, 640)

        expected_first = {
            (22, 102): 382,
            (22, 80): 296,
            (21, 98): 89,
            (9, 337): 488,
            (8, 114): 537,
            (20, 222): 99,
        }
        for (block, vertex), obj_id in expected_first.items():
            with self.subTest(block=block, vertex=vertex):
                self.assertEqual(
                    records_at(recs, block, vertex)[0].obj_id,
                    obj_id,
                )

    def test_achilles_records_and_damage_counts(self) -> None:
        self.assertEqual(len(self.achilles), 3275)
        self.assertEqual(
            Counter(r.damage for r in self.achilles),
            {160: 3243, 161: 32},
        )


if __name__ == "__main__":
    unittest.main()
