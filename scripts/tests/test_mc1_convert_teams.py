"""Unit tests for tools.mc1_convert.teams."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[2]
if str(_REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(_REPO_ROOT))

from tools.mc1_convert.teams import (
    ALIVE_FOR_DEAD,
    ALIVE_FOR_DEAD_OR_FLED,
    FORCE_IDS,
    GROUP_BASES,
    MC1_ALIGNMENT,
    MC2_ALIGNMENT,
    OBJECT_STATUS,
    ConvertError,
    mc1_team_to_mc2,
    remap_alignment_literal,
)


class TestMc1ConvertTeams(unittest.TestCase):
    def test_object_status(self) -> None:
        self.assertEqual(
            OBJECT_STATUS,
            {
                "NORMAL": 0,
                "STARTING_UP": 1,
                "SHUTTING_DOWN": 2,
                "SHUTDOWN": 3,
                "DESTROYED": 4,
                "NONEXIST": 5,
                "INACTIVE": 6,
                "WITHDRAWN": 7,
                "DISABLED": 8,
            },
        )

    def test_alive_for_dead_or_fled(self) -> None:
        self.assertIsInstance(ALIVE_FOR_DEAD_OR_FLED, frozenset)
        self.assertEqual(len(ALIVE_FOR_DEAD_OR_FLED), 6)
        self.assertEqual(
            ALIVE_FOR_DEAD_OR_FLED,
            frozenset(
                {
                    "NORMAL",
                    "STARTING_UP",
                    "SHUTTING_DOWN",
                    "SHUTDOWN",
                    "NONEXIST",
                    "INACTIVE",
                }
            ),
        )
        self.assertNotIn("WITHDRAWN", ALIVE_FOR_DEAD_OR_FLED)

    def test_alive_for_dead(self) -> None:
        self.assertIsInstance(ALIVE_FOR_DEAD, frozenset)
        self.assertIn("WITHDRAWN", ALIVE_FOR_DEAD)
        self.assertEqual(ALIVE_FOR_DEAD, ALIVE_FOR_DEAD_OR_FLED | {"WITHDRAWN"})

    def test_force_ids_and_group_bases(self) -> None:
        self.assertEqual(
            FORCE_IDS,
            {
                "PLAYER_FORCE": 500,
                "CLAN_FORCE": 501,
                "ALLIED_FORCE": 502,
            },
        )
        self.assertEqual(
            GROUP_BASES,
            {
                "PLAYER_LANCE0": 1,
                "CLAN_STAR0": 165,
            },
        )

    def test_alignment_tables(self) -> None:
        self.assertEqual(
            MC1_ALIGNMENT,
            {
                "CLAN": -1,
                "NEUTRAL": 0,
                "INNER_SPHERE": 1,
            },
        )
        self.assertEqual(
            MC2_ALIGNMENT,
            {
                "CLAN": 1,
                "NEUTRAL": -1,
                "INNER_SPHERE": 0,
            },
        )

    def test_remap_alignment_literal(self) -> None:
        self.assertEqual(remap_alignment_literal(-1), 1)
        self.assertEqual(remap_alignment_literal(0), -1)
        self.assertEqual(remap_alignment_literal(1), 0)

    def test_remap_alignment_literal_unknown_raises(self) -> None:
        with self.assertRaises(ConvertError):
            remap_alignment_literal(2)
        with self.assertRaises(ConvertError):
            remap_alignment_literal(-2)

    def test_mc1_team_to_mc2(self) -> None:
        self.assertEqual(mc1_team_to_mc2(0), 0)
        self.assertEqual(mc1_team_to_mc2(1), 1)
        self.assertEqual(mc1_team_to_mc2(2), 0)

    def test_mc1_team_to_mc2_unknown_raises(self) -> None:
        with self.assertRaises(ConvertError):
            mc1_team_to_mc2(5)


if __name__ == "__main__":
    unittest.main()
