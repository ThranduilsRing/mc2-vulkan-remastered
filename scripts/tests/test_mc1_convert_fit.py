"""Tests for tools.mc1_convert.fit."""

import os
import sys
import unittest
from pathlib import Path

SAMPLES_ROOT = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.mc1_convert.fit import ConvertError, parse_fit, write_fit  # noqa: E402


class ParseFitTests(unittest.TestCase):
    def test_synthetic(self) -> None:
        text = (
            "FITini\n"
            "[Part18]\n"
            "ul ObjectNumber = 44 \n"
            "b PlayerPart = True\n"
            "c TeamID = 0 // 0 = IS\n"
            "st ObjectProfile = \"PM100100\" // COM-A\n"
            "f PositionY =  2900 \n"
            "l[3] Mates = 18, 19, 20\n"
            "ul ModelID Version = 2\n"
            "[Commander0Group:0]\n"
            "l X = 1\n"
            "FITend\n"
            "[After]\n"
        )

        doc = parse_fit(text)

        self.assertEqual(doc.get("part18", "objectnumber"), 44)
        self.assertIs(doc.get("Part18", "PlayerPart"), True)
        self.assertEqual(doc.get("Part18", "TeamID"), 0)
        self.assertEqual(doc.get("Part18", "ObjectProfile"), "PM100100")
        self.assertEqual(doc.get("Part18", "PositionY"), 2900.0)
        self.assertIsInstance(doc.get("Part18", "PositionY"), float)
        self.assertEqual(doc.get("Part18", "Mates"), [18, 19, 20])
        self.assertEqual(doc.get("Part18", "ModelID Version"), 2)
        self.assertTrue(doc.has_block("commander0group:0"))
        self.assertFalse(doc.has_block("After"))
        self.assertEqual(doc.errors, [])
        self.assertEqual(doc.order, ["Part18", "Commander0Group:0"])
        self.assertEqual(doc.block("part18")["mates"].count, 3)

    def test_missing_fitini_raises_convert_error(self) -> None:
        with self.assertRaises(ConvertError):
            parse_fit("[A]\nul X = 1\nFITend\n")

        with self.assertRaises(ConvertError):
            parse_fit(" \n\n")

    def test_line_endings_are_normalised(self) -> None:
        doc = parse_fit("FITini\r\n[A]\rul X = 1\nFITend\r\n")

        self.assertEqual(doc.get("A", "X"), 1)
        self.assertEqual(doc.errors, [])

    def test_comment_inside_string_is_preserved(self) -> None:
        doc = parse_fit(
            "FITini\n"
            "[A]\n"
            "st Path = \"a//b\" // comment\n"
            "FITend\n"
        )

        self.assertEqual(doc.get("A", "Path"), "a//b")
        self.assertEqual(doc.errors, [])

    def test_duplicate_key_last_wins(self) -> None:
        doc = parse_fit(
            "FITini\n"
            "[A]\n"
            "ul X = 1\n"
            "ul X = 2\n"
            "FITend\n"
        )

        self.assertEqual(doc.get("a", "x"), 2)
        self.assertEqual(doc.errors, [])

    def test_negative_and_hex_integers(self) -> None:
        doc = parse_fit(
            "FITini\n"
            "[A]\n"
            "ul BaseColor = -16711936\n"
            "ul Mask = 0x10\n"
            "FITend\n"
        )

        self.assertEqual(doc.get("A", "BaseColor"), -16711936)
        self.assertEqual(doc.get("A", "Mask"), 16)
        self.assertEqual(doc.errors, [])

    def test_field_before_block_and_unrecognised_line_are_errors(self) -> None:
        doc = parse_fit(
            "FITini\n"
            "ul X = 1\n"
            "garbage\n"
            "[A]\n"
            "ul Y = 2\n"
            "FITend\n"
        )

        self.assertEqual(len(doc.errors), 2)
        self.assertEqual(doc.get("A", "Y"), 2)
        with self.assertRaises(KeyError):
            doc.get("A", "X")

    def test_failed_conversion_keeps_raw_string(self) -> None:
        doc = parse_fit(
            "FITini\n"
            "[A]\n"
            "ul Bad = not-a-number\n"
            "FITend\n"
        )

        self.assertEqual(doc.get("A", "Bad"), "not-a-number")
        self.assertEqual(len(doc.errors), 1)

    def test_get_default_and_missing_values(self) -> None:
        doc = parse_fit("FITini\n[A]\nul X = 1\nFITend\n")

        self.assertEqual(doc.get("missing", "X", 42), 42)
        self.assertEqual(doc.get("A", "missing", 42), 42)
        self.assertEqual(doc.get("A", "X", 42), 1)

        with self.assertRaises(KeyError):
            doc.get("missing", "X")

        with self.assertRaises(KeyError):
            doc.get("A", "missing")

        with self.assertRaises(KeyError):
            doc.block("missing")


class WriteFitTests(unittest.TestCase):
    def test_round_trip(self) -> None:
        doc = parse_fit(
            write_fit(
                [
                    (
                        "A",
                        [
                            ("st", "N", "x"),
                            ("b", "B", True),
                            ("f", "F", 1.5),
                            ("l", "L", [1, 2]),
                        ],
                    )
                ]
            )
        )

        self.assertEqual(doc.get("A", "N"), "x")
        self.assertIs(doc.get("A", "B"), True)
        self.assertEqual(doc.get("A", "F"), 1.5)
        self.assertEqual(doc.get("A", "L"), [1, 2])
        self.assertEqual(doc.errors, [])

    def test_writer_format(self) -> None:
        output = write_fit(
            [
                ("A", [("st", "N", "x"), ("b", "B", False)]),
                ("B", [("f", "F", 1.5), ("l", "L", [1, 2])]),
            ]
        )

        self.assertTrue(output.startswith("FITini\r\n\r\n"))
        self.assertTrue(output.endswith("FITend\r\n"))
        self.assertIn("[A]\r\n", output)
        self.assertIn("st N = \"x\"\r\n", output)
        self.assertIn("b B = FALSE\r\n", output)
        self.assertIn("\r\n\r\n[B]\r\n", output)
        self.assertIn("f F = 1.500000\r\n", output)
        self.assertIn("l[2] L = 1,2\r\n", output)


class SampleFitTests(unittest.TestCase):
    def test_sample_mission(self) -> None:
        path = SAMPLES_ROOT / "missions" / "MIS0101.FIT"
        if not path.is_file():
            self.skipTest(f"MC1 sample missing: {path}")
        doc = parse_fit(path.read_text(encoding="latin-1"))

        self.assertEqual(doc.get("Objectives", "NumObjectives"), 3)
        self.assertEqual(doc.get("Objective0", "Points"), 3000)
        self.assertEqual(doc.get("Objective2", "Points"), 4000)
        self.assertEqual(doc.get("Part18", "PositionX"), -3450.0)
        self.assertIs(doc.get("Teams", "AlliedTeam"), False)
        self.assertEqual(
            doc.get("Commander0Group:0", "Mates")[:3],
            [18, 19, 20],
        )
        self.assertEqual(doc.get("TerrainSystem", "TerrainFileName"), "M0101")


if __name__ == "__main__":
    unittest.main()
