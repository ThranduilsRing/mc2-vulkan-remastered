"""Campaign emit (queue lane 347): play order, entry counts, briefing text, content refusal."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.mc1_convert import campaign_emit  # noqa: E402
from tools.mc1_convert.errors import ConvertError  # noqa: E402
from tools.mc1_convert.emit import STAND_INS_PATH  # noqa: E402
from test_mc1_convert_content import make_install, mech_fit  # noqa: E402

MC1 = Path("A:/Games/MechCommander")


def need_mc1():
    if not (MC1 / "MISSION.FST").is_file():
        raise unittest.SkipTest("MC1 install missing")


class FileTextTest(unittest.TestCase):
    def test_groups_follow_operations_and_carry_text(self):
        E = campaign_emit.Entry
        entries = [E("mc1_0101", "mis0101", 1), E("mc1_0102", "mis0102", 1), E("mc1_0201", "mis0201", 2),
                   E("mc1_0506", "mis0506", None, False)]
        text = campaign_emit.campaign_file_text("base", entries, {"mc1_0101": ("Drop at dawn.", "Kill all | Hold")})
        self.assertIn("l GroupCount = 2", text)
        self.assertIn('st FileName = "mc1_0102"', text)
        self.assertIn('st Briefing = "Drop at dawn."', text)
        self.assertIn('st Objectives = "Kill all | Hold"', text)
        self.assertNotIn("mc1_0506", text)


class RealCampaignTest(unittest.TestCase):
    def test_order_and_counts(self):
        need_mc1()
        base = campaign_emit.campaign_entries(MC1, "base")
        chain = [e for e in base if e.in_campaign]
        self.assertEqual(len(chain), 30)
        self.assertEqual([e.scenario for e in base if not e.in_campaign], ["mis0506"])
        names = [e.scenario for e in chain]
        self.assertLess(names.index("mis0302"), names.index("mis0301"))
        self.assertEqual(chain[0].stem, "mc1_0101")
        dm = campaign_emit.campaign_entries(MC1, "dm")
        self.assertEqual(len(dm), 12)
        self.assertEqual(dm[0].stem, "mc1dm_01")

    def test_briefing_text_for_mis0101(self):
        need_mc1()
        mfst = campaign_emit.Mc1Fst.open(MC1 / "MISSION.FST")
        brief, objs = campaign_emit._mission_texts(mfst, "mis0101")
        self.assertGreater(len(brief), 40)
        self.assertTrue(objs)

    def test_stock_only_install_is_refused_naming_the_mission(self):
        need_mc1()
        stand_ins = json.loads(STAND_INS_PATH.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as d:
            make_install(Path(d), [b"FITini\r\nFITend\r\n", mech_fit("Uller", "uller")], csvs=["uller"], tgls=["uller"])
            entries = [e for e in campaign_emit.campaign_entries(MC1, "base") if e.scenario == "mis0101"]
            bad = campaign_emit.precheck(MC1, entries, stand_ins, Path(d))
            self.assertTrue(bad and bad[0].startswith("mc1_0101 (mis0101)"), bad)
            with self.assertRaises(ConvertError) as cm:
                campaign_emit.convert_campaign(MC1, ["base"], Path(d), Path(d) / "data" / "missions", Path(d), stand_ins)
            self.assertIn("lack content", str(cm.exception))
            self.assertFalse((Path(d) / "data" / "campaign").exists())


if __name__ == "__main__":
    unittest.main()
