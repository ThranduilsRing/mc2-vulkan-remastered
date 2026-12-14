"""Unit tests for ``tools.mc1_convert.abl_text``."""

from __future__ import annotations

import os
import sys
import unittest
from pathlib import Path


SAMPLES_ROOT = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.mc1_convert.abl_text import find_calls, includes, module_header, tokenize


SAMPLE_PATH = SAMPLES_ROOT / "missions" / "MIS0101.ABL"


def _read_sample() -> str:
    path = SAMPLE_PATH
    if not path.is_file():
        raise unittest.SkipTest(f"MC1 sample missing: {SAMPLE_PATH}")
    raw = path.read_bytes()
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1")


class TokenizeTests(unittest.TestCase):
    def test_lossless_round_trip_with_comments_strings_and_includes(self) -> None:
        src = (
            '#include_ "1_1INIT.ABI"\n'
            '  #include "misconst.abi"\n'
            '// a comment mentioning missingCall(1,2) and "quotes"\n'
            'x = "a string // with (parens) and , commas"; /* block\n'
            "multiple lines f(3) */\n"
            "y = ComputeValue_1(15, 183.5); // trailing comment\n"
        )

        tokens = tokenize(src)

        self.assertEqual("".join(token.text for token in tokens), src)

        position = 0
        for token in tokens:
            self.assertEqual(token.start, position)
            self.assertEqual(token.end, token.start + len(token.text))
            position = token.end
        self.assertEqual(position, len(src))

        kinds = [token.kind for token in tokens]
        self.assertIn("directive", kinds)
        self.assertIn("string", kinds)
        self.assertIn("line_comment", kinds)
        self.assertIn("block_comment", kinds)
        self.assertIn("ws", kinds)

        self.assertEqual(find_calls(src, "missingCall"), [])
        self.assertEqual(find_calls(src, "f"), [])


class FindCallsTests(unittest.TestCase):
    def test_spec_example_ignores_call_in_line_comment(self) -> None:
        src = (
            "x = getTerrainObjectPartId(15,183); "
            "// getterrainobjectpartid(1,2)"
        )

        calls = find_calls(src, "getterrainobjectpartid")

        self.assertEqual(len(calls), 1)
        self.assertEqual(calls[0].args, ("15", "183"))
        self.assertEqual(calls[0].name, "getTerrainObjectPartId")
        self.assertEqual(calls[0].name_start, src.index("getTerrainObjectPartId"))
        self.assertEqual(calls[0].open_paren, src.index("("))
        self.assertEqual(calls[0].close_paren, src.index(")"))

    def test_nested_calls_split_on_top_level_commas(self) -> None:
        self.assertEqual(
            find_calls("f(g(1,2), h(3))", "f")[0].args,
            ("g(1,2)", "h(3)"),
        )
        self.assertEqual(
            [call.name for call in find_calls("f(g(1,2), h(3))")],
            ["f", "g", "h"],
        )

    def test_strings_and_comments_do_not_affect_nesting_or_splitting(self) -> None:
        src = 'f("a,b(c)", /* x,y(z) */ 2); h(")", 3) // i(9)\n'

        self.assertEqual(
            find_calls(src, "f")[0].args,
            ('"a,b(c)"', "/* x,y(z) */ 2"),
        )
        self.assertEqual(find_calls(src, "h")[0].args, ('")"', "3"))
        self.assertEqual(find_calls(src, "i"), [])

    def test_empty_call_and_space_before_open_paren(self) -> None:
        self.assertEqual(find_calls("f()", "f")[0].args, ())
        self.assertEqual(find_calls("f (1)", "f")[0].args, ("1",))


class IncludesTests(unittest.TestCase):
    def test_spec_example(self) -> None:
        self.assertEqual(
            includes('#include_ "1_1INIT.ABI"\n'),
            [(0, 22, "1_1INIT.ABI")],
        )

    def test_preserves_case_skips_comments_and_allows_indentation(self) -> None:
        src = (
            '  #include_ "Dir/File.ABI"\n'
            '#include "other.abi"\n'
            '// #include "hidden.abi"\n'
        )

        result = includes(src)

        self.assertEqual(
            [filename for _start, _end, filename in result],
            ["Dir/File.ABI", "other.abi"],
        )
        self.assertEqual(result[0][0], 2)


class ModuleHeaderTests(unittest.TestCase):
    def test_spec_example(self) -> None:
        src = "// c\nmodule MissionBrain_1_1 : integer;\n"

        self.assertEqual(
            module_header(src),
            ("module", "MissionBrain_1_1", src.index(";") + 1),
        )

    def test_library_header_after_comment(self) -> None:
        src = "/* module Wrong; */\nlibrary RealLib : integer;\n"

        self.assertEqual(
            module_header(src),
            ("library", "RealLib", src.index(";", src.index("library")) + 1),
        )

    def test_module_only_in_comment_or_string_returns_none(self) -> None:
        src = '// module Foo;\nx = "library Bar;";\n'

        self.assertIsNone(module_header(src))


class SampleFileTests(unittest.TestCase):
    def test_mis0101_includes_and_isdeadorfled_calls(self) -> None:
        src = _read_sample()

        self.assertEqual("".join(token.text for token in tokenize(src)), src)

        names = [name for _start, _end, name in includes(src)]
        self.assertTrue(
            any("misconst.abi" in name for name in names),
            f"includes() names: {names!r}",
        )
        self.assertTrue(
            any("1_1INIT.ABI" in name for name in names),
            f"includes() names: {names!r}",
        )
        self.assertGreaterEqual(len(find_calls(src, "isdeadorfled")), 3)


if __name__ == "__main__":
    unittest.main()
