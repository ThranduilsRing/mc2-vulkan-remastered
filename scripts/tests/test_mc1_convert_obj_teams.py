"""Lane 165: MC1 turrets belong to the mission's enemy team; everything else stays neutral (-1)."""
import types
import unittest

from tools.mc1_convert import obj_teams as teams

STAND = {"object_names": {"410": ["lasturt", 21], "645": ["ngate", 22], "12": ["tree", 0]}}


def part(team, player=False):
    return types.SimpleNamespace(team_id=team, player_part=player)


class TeamsTest(unittest.TestCase):
    def test_enemy_is_the_most_common_non_player_team(self):
        m = types.SimpleNamespace(parts=[part(0, True), part(0, True), part(1), part(1), part(2)])
        self.assertEqual(teams.enemy_team(m), 1)
        self.assertEqual(teams.enemy_team(types.SimpleNamespace(parts=[part(0, True)])), -1)

    def test_only_turrets_get_a_team(self):
        self.assertEqual(teams.object_team(410, STAND, 1), 1)
        self.assertEqual(teams.object_team(645, STAND, 1), -1)
        self.assertEqual(teams.object_team(12, STAND, 1), -1)
        self.assertEqual(teams.object_team(999, STAND, 1), -1)

    def test_override_wins(self):
        self.assertEqual(teams.object_team(410, STAND, 1, {"turret_team": 2}), 2)


if __name__ == "__main__":
    unittest.main()
