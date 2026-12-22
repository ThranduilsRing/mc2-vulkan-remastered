"""Lane 166: MC1 pilot FITs become MC2 warrior FITs on the stock template."""
import types
import unittest

from tools.mc1_convert import parts, pilots

MC1 = """FITini
[General]
st Brain = "pbrain"
st Name =       "Beast"
l Rank =        0
st Callsign =   "BEAST"
ul ID =         51
[Skills]
c Piloting =    35
c Gunnery =     50
FITEnd
"""
TEMPLATE = """FITini
[General]
st Name =       "REGULAR"
l Rank =        1
l DescIndex =   42032
st Callsign =   "REGULAR"
ul ID =         51
l PictureIndex = 26
[Skills]
c Piloting =    05
c Jumping =     05
c Gunnery =     40
FITend"""


class PilotsTest(unittest.TestCase):
    def test_template_desc_index_does_not_override_the_pilot_name(self):
        out = pilots.convert(MC1, TEMPLATE, "PMW00051")
        self.assertNotIn("42032", out)
        self.assertIn("DescIndex =   -1", out)

    def test_mc1_values_replace_template_values(self):
        out = pilots.convert(MC1, TEMPLATE, "PMW00051")
        self.assertIn('st Name =       "Beast"', out)
        self.assertIn('st Callsign =   "BEAST"', out)
        self.assertIn("l Rank =        0", out)
        self.assertIn("c Piloting =    35", out)
        self.assertIn("c Gunnery =     50", out)
        self.assertIn("c Jumping =     05", out)        # absent in MC1: template value
        self.assertIn("l PictureIndex = 26", out)       # MC2-only key kept
        self.assertTrue(out.startswith("FITini\r\n// converted from MC1"))

    def test_warrior_block_uses_the_converted_profile(self):
        m = types.SimpleNamespace(warriors=[types.SimpleNamespace(index=0, profile="PMW00051", brain="pbrain"),
                                            types.SimpleNamespace(index=1, profile="PMW99999", brain="pbrain")], parts=[])
        blocks = dict(parts.warrior_part_blocks(m, {"pilots": {"*": "pmwregular"}, "profiles": {}},
                                                {"PMW00051": pilots.profile_name("PMW00051")}))
        self.assertEqual(blocks["Warrior0"][0], ("st", "Profile", "mc1_pmw00051"))
        self.assertEqual(blocks["Warrior1"][0], ("st", "Profile", "pmwregular"))


if __name__ == "__main__":
    unittest.main()
