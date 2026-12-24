"""Player deployment at the MC1 drop zone with the override lance (queue lane 162)."""
import sys
import unittest
from dataclasses import replace
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.mc1_convert import deploy  # noqa: E402
from tools.mc1_convert.errors import ConvertError  # noqa: E402
from tools.mc1_convert.mission_src import Mc1Mission, Mc1Part, Mc1Warrior  # noqa: E402

ZONE = {"numslots": 3, "positionx": -1900.0, "positiony": 1410.0,
        "offsetx0": 0.0, "offsety0": 0.0, "rotation0": 45.0,
        "offsetx1": -71.0, "offsety1": 71.0, "rotation1": 45.0,
        "offsetx2": -71.0, "offsety2": -71.0, "rotation2": 45.0}


def part(i, player, pilot):
    return Mc1Part(i, 44, 2, player, 1, 0 if player else 1, 0 if player else 1, "PM100100", pilot,
                   -3450.0, 2900.0, 0.0, 1, 1, {})


def mission(zones=(ZONE,)):
    return Mc1Mission("s", "M0101", "brf0101.txt", "", 85, False, [],
                      [Mc1Warrior(i, f"PMW000{i}", "pbrain", {}) for i in (1, 18, 19, 20)],
                      [part(1, False, 1), part(18, True, 18), part(19, True, 19), part(20, True, 20)], [], list(zones))


LANCE = {"lance": [{"pilot": "pmw00051"}, {"pilot": "PMW00065"}, {"pilot": "PMW00066"}]}


class DeployTest(unittest.TestCase):
    def test_player_parts_take_the_zone_slots(self):
        m = deploy.deploy_player(mission())
        got = [(p.x, p.y, p.rotation) for p in m.parts if p.player_part]
        self.assertEqual(got, [(-1900, 1410, 45), (-1971, 1481, 45), (-1971, 1339, 45)])
        self.assertEqual((m.parts[0].x, m.parts[0].y), (-3450.0, 2900.0))   # enemies untouched
        self.assertEqual(deploy.start_position(m), (-1900.0, 1410.0))

    def test_inactive_player_parts_keep_their_own_position(self):
        m = mission()
        parts = [replace(p, active=0) if p.index == 19 else p for p in m.parts]
        got = deploy.deploy_player(replace(m, parts=parts))
        by = {p.index: (p.x, p.y) for p in got.parts}
        self.assertEqual(by[19], (-3450.0, 2900.0))   # Active=0: the unit to find or escort stays put
        self.assertEqual(by[18], (-1900, 1410))
        self.assertEqual(by[20], (-1971, 1481))      # the next slot is not wasted on the inactive part

    def test_override_lance_replaces_player_pilots_in_slot_order(self):
        m = deploy.deploy_player(mission(), LANCE)
        self.assertEqual([w.profile for w in m.warriors], ["PMW0001", "PMW00051", "PMW00065", "PMW00066"])

    def test_no_zone_is_unchanged(self):
        m = mission(zones=())
        self.assertIs(deploy.deploy_player(m, LANCE), m)

    def test_slots_fill_zone_by_zone_and_extra_parts_stay(self):
        small = dict(ZONE, numslots=1)
        two = dict(ZONE, numslots=1, positionx=100.0, positiony=200.0)
        m = deploy.deploy_player(mission(zones=(small, two)))
        got = [(p.x, p.y) for p in m.parts if p.player_part]
        self.assertEqual(got, [(-1900, 1410), (100, 200), (-3450.0, 2900.0)])

    def test_wrong_pilot_count_refused(self):
        with self.assertRaises(ConvertError):
            deploy.deploy_player(mission(), {"lance": LANCE["lance"][:2]})

    def test_mis0101_override_is_the_reference_lance(self):
        o = deploy.load_overrides("MIS0101")
        self.assertEqual([e["pilot"] for e in o["lance"]], ["PMW00051", "PMW00065", "PMW00066"])


if __name__ == "__main__":
    unittest.main()
