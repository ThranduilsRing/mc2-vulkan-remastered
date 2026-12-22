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


def _swash_block():
    m = re.search(r"if \(coastWeight > 0\.0\) \{(.*?)\n            if \(wv >= 3 && shorelineLook == 1", WATER, re.S)
    assert m, "thin swash block (if (coastWeight > 0.0) ... if (wv >= 3 && ...) not found"
    return m.group(1)


def test_swash_reach_stays_thin():
    # The reach (wu) is base + amplitude * sin: a wide reach turns the thin swash back into a foam sheet.
    block = _swash_block()
    m = re.search(r"float reach = ([0-9.]+)\s*\+\s*([0-9.]+)\s*\*\s*sin\(", block)
    assert m, "swash 'float reach = base + amp * sin(...)' not found"
    base, amp = float(m.group(1)), float(m.group(2))
    assert base > 0.0, "swash reach base must be positive (zero reach = no swash)"
    assert base + abs(amp) <= 12.0, f"swash reach {base}+{amp} wu is no longer thin"
    assert abs(amp) < base, "swash reach must stay positive over the whole sine cycle"


def test_swash_foamMix_is_not_switched_off():
    block = _swash_block()
    m = re.search(r"foamMix = lerp\(0\.0, 2\.0 \* foamMean, lip\)([^;]*);", block)
    assert m, "thin swash foamMix line not found"
    factors = [f.strip() for f in m.group(1).split("*") if f.strip()]
    assert factors == ["coastWeight"], f"swash foamMix has unexpected factors: {factors}"
    # foamMean and lip must stay live (non-constant-off), and coastWeight must still have a nonzero range.
    assert re.search(r"float foamMean = 0\.24 \* reach / filteredReach;", block), "foamMean no longer scales a live reach"
    assert re.search(r"float lip = 1\.0 - smoothstep\(0\.0, filteredReach, distanceToEdge\);", block), "lip no longer covers the reach"
    assert re.search(r"float coastWeight = \(1\.0 - \(shorelineLook == 1 \? smoothstep\(170\.0, 260\.0, shoreDistance\)", WATER), \
        "coastWeight definition changed"
