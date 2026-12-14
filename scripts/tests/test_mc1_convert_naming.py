"""Tests for tools.mc1_convert.naming."""

import sys
import unittest
from pathlib import Path

_CANDIDATE_ROOT = Path(__file__).resolve().parents[2]
if (_CANDIDATE_ROOT / "tools" / "mc1_convert").is_dir():
    _candidate = str(_CANDIDATE_ROOT)
    if _candidate not in sys.path:
        sys.path.insert(0, _candidate)

from tools.mc1_convert.naming import (  # noqa: E402
    STOCK_RESERVED,
    ConvertError,
    brain_name,
    check_collision,
    include_name,
    mission_stem,
)


class TestStockReserved(unittest.TestCase):
    def test_stock_reserved_contents(self):
        self.assertEqual(
            STOCK_RESERVED,
            {
                "m0101",
                "mc2_01",
                "pbrain",
                "unipbrain",
                "misconst",
                "oconst",
                "unitconst",
                "ubinit",
                "orders",
                "miscfunc",
                "corebrain",
            },
        )


class TestMissionStem(unittest.TestCase):
    def test_standard_mis_scenario(self):
        self.assertEqual(mission_stem("mis0101"), "mc1_0101")

    def test_uppercase_mis_scenario(self):
        self.assertEqual(mission_stem("MIS0302"), "mc1_0302")

    def test_mixed_case_mis_scenario(self):
        self.assertEqual(mission_stem("Mis0426"), "mc1_0426")

    def test_nonstandard_names_are_prefixed_and_lowered(self):
        self.assertEqual(mission_stem("e3_0101a"), "mc1_e3_0101a")
        self.assertEqual(mission_stem("MCXS0426"), "mc1_mcxs0426")

    def test_wrong_digit_count_is_not_standard(self):
        self.assertEqual(mission_stem("mis010"), "mc1_mis010")
        self.assertEqual(mission_stem("mis01011"), "mc1_mis01011")


class TestBrainName(unittest.TestCase):
    def test_pbrain_is_reused_in_any_case(self):
        self.assertEqual(brain_name("pbrain"), "pbrain")
        self.assertEqual(brain_name("PBrain"), "pbrain")
        self.assertEqual(brain_name("PBRAIN"), "pbrain")

    def test_other_brain_is_prefixed(self):
        self.assertEqual(brain_name("m0101uller"), "mc1_m0101uller")

    def test_other_brain_is_lowered(self):
        self.assertEqual(brain_name("SomeBrain"), "mc1_somebrain")


class TestIncludeName(unittest.TestCase):
    def test_misconst_is_reused_in_any_case(self):
        self.assertEqual(include_name("misconst.abi"), "misconst.abi")
        self.assertEqual(include_name("MISCONST.ABI"), "misconst.abi")
        self.assertEqual(include_name("MisConst.Abi"), "misconst.abi")

    def test_other_include_is_prefixed_and_lowered(self):
        self.assertEqual(include_name("1_1INIT.ABI"), "mc1_1_1init.abi")

    def test_stock_include_is_not_reused(self):
        self.assertEqual(include_name("OConst.abi"), "mc1_oconst.abi")
        self.assertEqual(include_name("UNITCONST.ABI"), "mc1_unitconst.abi")
        self.assertEqual(include_name("ubinit.abi"), "mc1_ubinit.abi")


class TestCheckCollision(unittest.TestCase):
    def test_stock_mission_name_raises(self):
        with self.assertRaises(ConvertError):
            check_collision("m0101.fit", {"m0101"})

    def test_converted_mission_name_passes_against_stock_reserved(self):
        self.assertIsNone(check_collision("mc1_0101.fit", STOCK_RESERVED))

    def test_comparison_ignores_case_and_extension(self):
        with self.assertRaises(ConvertError):
            check_collision("M0101.FIT", STOCK_RESERVED)
        with self.assertRaises(ConvertError):
            check_collision("OConst.abi", STOCK_RESERVED)
        with self.assertRaises(ConvertError):
            check_collision("unipbrain.abl", STOCK_RESERVED)
        with self.assertRaises(ConvertError):
            check_collision("unitconst.abi", STOCK_RESERVED)
        with self.assertRaises(ConvertError):
            check_collision("ubinit.abi", STOCK_RESERVED)

    def test_stock_names_are_lowercased(self):
        with self.assertRaises(ConvertError):
            check_collision("m0101.fit", {"M0101"})

    def test_deliberate_reuses_pass(self):
        self.assertIsNone(check_collision("pbrain.abl", STOCK_RESERVED))
        self.assertIsNone(check_collision("PBrain", STOCK_RESERVED))
        self.assertIsNone(check_collision("misconst.abi", STOCK_RESERVED))
        self.assertIsNone(check_collision("MISCONST.ABI", STOCK_RESERVED))

    def test_converted_names_pass(self):
        self.assertIsNone(check_collision("mc1_m0101uller.abl", STOCK_RESERVED))
        self.assertIsNone(check_collision("mc1_oconst.abi", STOCK_RESERVED))
        self.assertIsNone(check_collision("mc1_0101.fit", STOCK_RESERVED))


if __name__ == "__main__":
    unittest.main()
