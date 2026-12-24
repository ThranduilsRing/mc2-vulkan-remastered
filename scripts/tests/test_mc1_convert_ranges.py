"""MC1's weapon ranges in the campaign's gamesys.fit, its running speeds and the sizes."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.mc1_convert import install_pool, ranges, sizes, speeds  # noqa: E402
from tools.pak_append import ST_RAW, PacketRecord, read_packets, write_pak  # noqa: E402

STOCK = ("[General]\r\nf[3] WeaponRange = 60, 140, 200\r\n[WeaponRanges]\r\nf[2] Short = 0.0, 60.0\r\nf[2] Medium = 30.0, 120.0\r\n"
         "f[2] Long = 60.0, 180.0\r\nf[5] OptimalRangePoints = 20.0, 45.0, 100.0, 100.0, 160.0\r\n\r\n[Multiplayer]\r\nf WarpFactor = 360.0\r\n")


class Ranges(unittest.TestCase):
    def test_only_the_weapon_ranges_change(self):
        out = ranges.gamesys_text(STOCK, [(0, 75), (25, 150), (50, 225)], ranges.order_distances(STOCK))
        want = STOCK.replace("0.0, 60.0", "0.0, 75.0").replace("30.0, 120.0", "25.0, 150.0").replace("60.0, 180.0", "50.0, 225.0").replace(
            "20.0, 45.0, 100.0, 100.0, 160.0", "25.0, 65.0, 100.0, 140.0, 200.0\r\nf[3] OrderRanges = 60.0, 140.0, 200.0")
        self.assertEqual(out, want)

    def test_sensor_reach_is_base_times_factor(self):
        rows = "".join(f"{i},n,s,Sensors" + ",x" * 19 + f",{f}\n" for i, f in ((13, 1), (14, 1.25), (15, 1.5), (16, 1.1)))
        self.assertEqual(ranges.sensor_cells(rows, "f BaseSensorRange = 350.0\n"), {13: 350, 14: 437.5, 15: 525, 17: 385})
        sheet = "Item12MasterId,68,-1,-1,16,C Standard Sensors,1\r\nItem13MasterId,94,-1,-1,16,Standard Optics,1\r\n"
        self.assertEqual(ranges.clan_sensor(sheet), sheet.replace("16,C", "17,C"))

    def test_sight_goes_by_the_ground_level(self):
        mc1 = list(range(256))   # tile count = level
        table = ranges.sight_table("l[256] VisualRangeTable =\n\t" + ",".join(map(str, mc1)) + "\n\n")
        for level in range(1, 23):
            self.assertEqual(table[int((level * 22 - 16) / (484 / 256))], level)
        out = ranges.with_sight("l[256] VisualRangeTable =\r\n\t9,9,\r\n\t9,9\r\n\r\n[X]\r\n", table)
        self.assertEqual(out.count(","), 255)
        self.assertTrue(out.endswith("\r\n\r\n[X]\r\n"))

    def test_the_legs_speed_up_as_much_as_the_run(self):
        ini = "".join(f"[Gestures{g}]\nf StartVel={a}\nf EndVel={b}\n" for g, a, b in ((4, 12.0, 12.0), (6, 12.0, 27.0), (7, 27.0, 27.0), (8, 27.0, 12.0)))
        out, factor = speeds.run_ini(ini, 36.0)
        self.assertEqual(out, ini.replace("27.0", "36.000000"))
        joint = b"hip".ljust(29, b"\0") + struct.pack("<IffII", 31, 30.0, 160.0, 4, 0) + b"turn"
        raw = struct.pack("<II", 0, 2) + joint * 2
        self.assertEqual(speeds.faster_agl(raw, factor), raw.replace(struct.pack("<f", 30.0), struct.pack("<f", 40.0)))

    def test_a_larger_model_steps_slower_not_faster(self):
        clip = struct.pack("<II25siIffII3f", 0xBADDECAF, 1, b"hip", 0, 1, 30.0, 4800.0, 0, 12, 1.0, 2.0, 3.0)
        self.assertEqual(struct.unpack("<II25siIffII3f", sizes.scale_animation(clip, 1.5, True))[5:], (20.0, 4800.0, 0, 12, 1.5, 3.0, 4.5))
        self.assertEqual(struct.unpack_from("<f", sizes.scale_animation(clip, 1.5, False), 41)[0], 30.0)
        shape = struct.pack("<IIIII6f", 0xBAFDECAF, 1, 0, 1, 1, 1, 2, 3, 0.5, 0.5, 0.5) + bytes(4) + struct.pack("<II6f50x", 0, 0, 4, 5, 6, 7, 8, 9)
        new = sizes.scale_shape(shape, 2.0)
        self.assertEqual(struct.unpack_from("<6f", new, 20), (2, 4, 6, 0.5, 0.5, 0.5))   # the normal stays
        self.assertEqual(struct.unpack_from("<6f", new, 56), (8, 10, 12, 14, 16, 18))

    def test_a_small_tree_is_a_renamed_copy_of_the_stock_tree(self):
        trees = [f'st Name="{n}"\nst AppearanceName="{n}"\nul DmgLevel=1\n'.encode() for n in ("Oak1", "Oak2", "Maple3")]
        with tempfile.TemporaryDirectory() as d:
            pak = Path(d, "object2.pak")
            write_pak([PacketRecord(i, ST_RAW, t) for i, t in enumerate(trees)], pak)
            ids = install_pool.add_trees(pak)
            new = read_packets(pak)
        self.assertEqual([p.payload for p in new[:3]], trees)
        self.assertEqual(new[ids["strength:216"]].payload, trees[1].replace(b"Oak2", b"birchclump1"))
        self.assertEqual(new[ids["strength:224"]].payload, trees[0].replace(b"Oak1", b"oakclump"))


if __name__ == "__main__":
    unittest.main()
