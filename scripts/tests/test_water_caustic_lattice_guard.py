"""Guard: the 11-30 water fix (no sine caustic lattice, old swash sheet gone) stays in the shaders.

Merge V reverted it once (bd54a1e1d) and a later re-merge was a git no-op, so the owner saw the
lattice again (editor-water-rca-1201). This checks content, not ancestry.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WATER = (ROOT / "shaders/vulkan/water_geom.frag.slang").read_text(encoding="utf-8")
TERRAIN = (ROOT / "shaders/vulkan/terrain_tier1.frag.slang").read_text(encoding="utf-8")


def test_water_has_no_caustic_filament():
    assert "gsCausticFilament" not in WATER
    assert "causticAdd" not in WATER


def test_terrain_has_no_sine_caustic():
    assert "caustic = pow(" not in TERRAIN


def test_swash_is_thin_and_always_on():
    # WATER-05.2 (owner 12-17): the thin swash from the field's waterline is always on; the old foamAll sheet is gone.
    assert "foamAll" not in WATER
    lines = re.findall(r"foamMix = lerp\(0\.0, 2\.0 \* foamMean, lip\)[^;]*;", WATER)
    assert lines, "thin swash foamMix line not found"
    assert all("F.foam.x" not in ln for ln in lines), lines
