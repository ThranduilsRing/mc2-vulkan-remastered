"""Tests for tools.mc1_convert.campaign."""

from __future__ import annotations

import os

import sys
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[2]
if str(_REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(_REPO_ROOT))

from tools.mc1_convert.campaign import Campaign, Scenario, Segment, read_campaign


def _sample_path() -> Path:
    path = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples")) / "missions" / "mechcmdr1.fit"
    if not path.is_file():
        raise unittest.SkipTest(f"MC1 sample missing: {path}")
    return path


def _sample_text() -> str:
    return _sample_path().read_text(encoding="latin-1")


class TestReadCampaignSample(unittest.TestCase):
    campaign: Campaign

    @classmethod
    def setUpClass(cls) -> None:
        cls.campaign = read_campaign(_sample_text())

    def test_scenario_count_and_last_scenario(self) -> None:
        self.assertEqual(len(self.campaign.scenarios), 71)
        self.assertEqual(self.campaign.last_scenario, 29)

    def test_movies(self) -> None:
        self.assertEqual(self.campaign.movies[0], "logos1")

    def test_scenarios(self) -> None:
        self.assertEqual(
            self.campaign.scenarios[12],
            Scenario(12, "mis0302", 3, 1),
        )
        self.assertEqual(self.campaign.scenarios[13].name, "mis0301")
        self.assertEqual(self.campaign.scenarios[70].name, "MCXS0426")
        self.assertIsNone(self.campaign.scenarios[70].operation)

    def test_segments(self) -> None:
        self.assertEqual(len(self.campaign.segments), 72)
        self.assertEqual(
            self.campaign.segments[0],
            Segment(0, 0, 10, 1, 0, 0),
        )
        self.assertEqual(self.campaign.segments[1].state, 3)
        self.assertEqual(self.campaign.segments[1].scenario, 0)
        self.assertEqual(self.campaign.segments[2].state, 11)
        self.assertEqual(self.campaign.segments[2].scenario, 1)
        self.assertEqual(self.campaign.segments[71].next_segment, 16)
        self.assertEqual(self.campaign.segments[71].scenario, 70)

    def test_play_order(self) -> None:
        play_order = self.campaign.play_order()
        self.assertEqual(play_order[:3], ["mis0101", "mis0102", "mis0103"])
        self.assertEqual(play_order[12], "mis0302")
        self.assertEqual(len(play_order), 30)
        self.assertEqual(play_order[29], "mis0507")
        # Index order, not name order.
        self.assertEqual(play_order[12:14], ["mis0302", "mis0301"])


class TestPlayOrder(unittest.TestCase):
    def test_index_order_not_name_order_and_last_scenario_truncation(self) -> None:
        campaign = Campaign(
            movies=[],
            scenarios=[
                Scenario(1, "mis0301", None, None),
                Scenario(0, "mis0302", None, None),
                Scenario(2, "mis0507", None, None),
            ],
            last_scenario=1,
            segments=[],
        )
        self.assertEqual(campaign.play_order(), ["mis0302", "mis0301"])


if __name__ == "__main__":
    unittest.main()
