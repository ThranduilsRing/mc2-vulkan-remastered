"""Lane 163: [MissionSettings] name, drop limit, briefing and reference markers for converted MC1 missions."""
import types
import unittest

from tools.mc1_convert import deploy, settings

BRF = b'****CLASSIFIED****%n----------%n%nDestroy Camp "Alpha" HQ.%nThen%nleave.%n%n<<<<END'


class SettingsTest(unittest.TestCase):
    def test_blurb_keeps_lines_without_double_quotes(self):
        text = settings.blurb(BRF)
        self.assertNotIn('"', text)
        self.assertGreater(text.count("\n"), 1)
        self.assertIn("Camp 'Alpha' HQ", text)

    def test_override_wins_over_mc1_tonnage_and_name(self):
        m = types.SimpleNamespace(max_tonnage=85)
        got = dict(settings.settings_fields(m, {"max_tonnage": 90, "mission_name": "In The Beginning"}, "mc1_0101", BRF))
        self.assertEqual(got["DropWeightLimit"], "90.000000")
        self.assertEqual(got["MissionName"], '"In The Beginning"')
        self.assertTrue(got["Blurb2"].startswith('"****CLASSIFIED'))
        self.assertEqual(got["Blurb2UseResourceString"], "FALSE")

    def test_without_override_mc1_values_and_stem(self):
        got = dict(settings.settings_fields(types.SimpleNamespace(max_tonnage=85), {}, "mc1_0102", None))
        self.assertEqual((got["DropWeightLimit"], got["MissionName"]), ("85.000000", '"mc1_0102"'))
        self.assertNotIn("Blurb2", got)

    def test_support_is_mc1s_counted_strikes(self):
        fields = lambda *n: dict(settings.settings_fields(types.SimpleNamespace(max_tonnage=85, support=n), {}, "x", None))
        some, none = fields(2, 4, 1, 0), fields(0, 0, 0, 0)
        self.assertEqual([some["Strikes" + k] for k in ("Large", "Small", "Sensor", "Camera")], [2, 4, 1, 0])
        self.assertEqual((some["ResourcePoints"], some["AirStrikesEnabledDefault"], some["SensorProbesEnabledDefault"]), (44000, "TRUE", "TRUE"))
        self.assertEqual((some["RepairVehicleEnabledDefault"], some["SalvageCraftEnabledDefault"]), ("FALSE", "FALSE"))
        self.assertEqual((none["ResourcePoints"], none["AirStrikesEnabledDefault"], none["SensorProbesEnabledDefault"]), (0, "FALSE", "FALSE"))

    def test_each_mc1_building_gets_a_stand_in_of_its_own_strength(self):
        import tempfile
        from pathlib import Path

        from tools.mc1_convert.install_pool import add_strengths
        from tools.pak_append import ST_RAW, PacketRecord, read_packets, write_pak
        def pak(name, *levels):
            write_pak([PacketRecord(i, ST_RAW, b"[ObjectType]\r\nf DmgLevel = %f\r\n" % v) for i, v in enumerate(levels)], tmp / name)
            return tmp / name
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            ours, mc1 = pak("ours", 0, 5, 20), pak("mc1", 0, 13, 13, 5, 7, 7)
            table = {"objects": {"1": 1, "2": 1, "3": 1, "4": 2, "5": 2}, "object_names": {"1": ["a", 1], "2": ["b", 18], "3": ["c", 1], "4": ["d", 21], "5": ["tree", 0]}}
            self.assertEqual(add_strengths(ours, mc1, table), {"strength:1": 3, "strength:2": 3, "strength:4": 4})
            self.assertEqual([float(p.payload.split()[-1]) for p in read_packets(ours)], [0, 5, 20, 13, 7])

    def test_extra_marker_is_an_unresolved_secondary_objective(self):
        blocks = dict(settings.extra_marker_objectives({"extra_markers": [{"title": "4", "x": -1230, "y": -5990}]}, 3))
        f = {k: v for _t, k, v in blocks["Team0Objective3"]}
        self.assertEqual((f["Priority"], f["MarkerX"], f["MarkerY"], f["DisplayMarker"]), (2, -1230.0, -5990.0, True))
        self.assertIn("Team0Objective3Condition0", blocks)

    def test_mis0101_reference_values(self):
        o = deploy.load_overrides("mis0101")
        self.assertEqual((o["max_tonnage"], o["mission_name"], len(o["extra_markers"])), (90, "In The Beginning", 1))


if __name__ == "__main__":
    unittest.main()
