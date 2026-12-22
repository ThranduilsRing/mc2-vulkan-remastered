"""Black-box pins for text_tool (INFRA-06.2 S9): command line in, atlas bitmap + .glyph table + console out.

  MC2_TEXTTOOL_EXE            text_tool executable (default: build64-ninja/out/text_tool/text_tool)
  MC2_TEXTTOOL_BASELINE_EXE   optional second executable; every output must match it byte for byte
"""
import os
import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import console_child  # noqa: E402
EXE = ".exe" if sys.platform == "win32" else ""

TOOL = Path(os.environ.get("MC2_TEXTTOOL_EXE") or REPO / "build64-ninja" / "out" / "text_tool" / ("text_tool" + EXE))
BASELINE = os.environ.get("MC2_TEXTTOOL_BASELINE_EXE")
FONTS = REPO / "3rdparty" / "imgui" / "misc" / "fonts"
FONT_NAMES = ["DroidSans.ttf", "Cousine-Regular.ttf", "agency.ttf"]
SIZES = [8, 13, 16, 24, 99]

pytestmark = pytest.mark.skipif(not TOOL.exists(), reason="text_tool not built")


def run(exe, args, cwd):
    return subprocess.run([str(exe), *args], cwd=cwd, capture_output=True, timeout=120,
                          **console_child.child_kwargs(redirected=True))


def exes():
    return [TOOL] + ([Path(BASELINE)] if BASELINE else [])


def bmp_dims(data):
    assert data[:2] == b"BM"
    w, h = struct.unpack_from("<ii", data, 18)
    return w, abs(h)


@pytest.mark.parametrize("exe", exes(), ids=lambda p: p.parent.name)
@pytest.mark.parametrize("font", FONT_NAMES)
def test_outputs_have_the_documented_layout(exe, font, tmp_path):
    result = run(exe, [str(FONTS / font), "16", "f"], tmp_path)
    assert result.returncode == 0
    glyph = (tmp_path / "f.glyph").read_bytes()
    assert len(glyph) == 20 + 223 * 32
    count, start, advance, ascent, skip = struct.unpack_from("<5I", glyph)
    assert (count, start) == (223, 32)
    w, h = bmp_dims((tmp_path / "f.bmp").read_bytes())
    assert w & (w - 1) == 0 and h & (h - 1) == 0
    assert w >= 32 * advance and h >= 7 * skip and w < 2 * 32 * advance and h < 2 * 7 * skip
    for n in range(223):
        minx, maxx, miny, maxy, adv, valid, u, v = struct.unpack_from("<5iIII", glyph, 20 + 32 * n)
        if valid:
            assert u == (n % 32) * advance and v == (n // 32) * skip
            assert adv <= advance
        else:
            assert (minx, maxx, miny, maxy, adv, u, v) == (0,) * 7
    text = result.stdout.decode(errors="replace").replace("\r\n", "\n")
    assert text.startswith("The font max height is: ")
    assert "size:16\n" in text


@pytest.mark.parametrize("exe", exes(), ids=lambda p: p.parent.name)
def test_argument_errors(exe, tmp_path):
    usage = run(exe, [], tmp_path)
    assert usage.returncode == 1 and b"<font_name.ttf> <size> <out_font_name>" in usage.stdout
    assert run(exe, ["a.ttf", "8"], tmp_path).returncode == 1
    for bad, number in (("0", 0), ("-3", -3), ("100", 100), ("abc", 0)):
        r = run(exe, [str(FONTS / "DroidSans.ttf"), bad, "f"], tmp_path)
        assert r.returncode == 1 and r.stdout.strip() == b"Invalid font size: %d" % number
        assert not (tmp_path / "f.glyph").exists()
    missing = run(exe, [str(tmp_path / "nope.ttf"), "12", "f"], tmp_path)
    assert missing.returncode == 1 and b"TTF_OpenFont:" in missing.stdout


@pytest.mark.parametrize("exe", exes(), ids=lambda p: p.parent.name)
def test_text_after_the_size_and_extra_arguments_are_ignored(exe, tmp_path):
    font = str(FONTS / "DroidSans.ttf")
    for args in ([font, "16", "plain"], [font, "16abc", "suffix"], [font, "16", "extra", "more"]):
        assert run(exe, args, tmp_path).returncode == 0
    for ext in (".glyph", ".bmp"):
        plain = (tmp_path / ("plain" + ext)).read_bytes()
        assert (tmp_path / ("suffix" + ext)).read_bytes() == plain
        assert (tmp_path / ("extra" + ext)).read_bytes() == plain
    assert not (tmp_path / "more.glyph").exists()


@pytest.mark.parametrize("exe", exes(), ids=lambda p: p.parent.name)
def test_unwritable_output_is_reported_but_is_no_failure(exe, tmp_path):
    r = run(exe, [str(FONTS / "DroidSans.ttf"), "16", "nodir/f"], tmp_path)
    assert r.returncode == 0 and b"fopen: " in r.stdout
    assert list(tmp_path.iterdir()) == []


def test_outputs_match_baseline(tmp_path):
    if not BASELINE:
        pytest.skip("no baseline exe")
    for font in FONT_NAMES:
        for size in SIZES:
            outs = []
            for index, exe in enumerate(exes()):
                work = tmp_path / f"{font}{size}_{index}"
                work.mkdir()
                r = run(exe, [str(FONTS / font), str(size), "o"], work)
                outs.append((r.returncode, r.stdout.replace(b"\r\n", b"\n"),
                             (work / "o.glyph").read_bytes() if (work / "o.glyph").exists() else None,
                             (work / "o.bmp").read_bytes() if (work / "o.bmp").exists() else None))
            assert outs[0] == outs[1], (font, size)
