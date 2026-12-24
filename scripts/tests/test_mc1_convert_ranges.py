"""MC1's weapon ranges in the campaign's gamesys.fit."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.mc1_convert import ranges  # noqa: E402

STOCK = ("[General]\r\nf[3] WeaponRange = 60, 140, 200\r\n[WeaponRanges]\r\nf[2] Short = 0.0, 60.0\r\nf[2] Medium = 30.0, 120.0\r\n"
         "f[2] Long = 60.0, 180.0\r\nf[5] OptimalRangePoints = 20.0, 45.0, 100.0, 100.0, 160.0\r\n\r\n[Multiplayer]\r\nf WarpFactor = 360.0\r\n")


class Ranges(unittest.TestCase):
    def test_only_the_weapon_ranges_change(self):
        out = ranges.gamesys_text(STOCK, [(0, 75), (25, 150), (50, 225)], ranges.order_distances(STOCK))
        want = STOCK.replace("0.0, 60.0", "0.0, 75.0").replace("30.0, 120.0", "25.0, 150.0").replace("60.0, 180.0", "50.0, 225.0").replace(
            "20.0, 45.0, 100.0, 100.0, 160.0", "25.0, 65.0, 100.0, 140.0, 200.0\r\nf[3] OrderRanges = 60.0, 140.0, 200.0")
        self.assertEqual(out, want)


if __name__ == "__main__":
    unittest.main()
