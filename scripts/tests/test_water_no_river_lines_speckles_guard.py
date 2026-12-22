"""Guard: owner 12-18 water fix (652): no river-flow line field, no thresholded crest-glow speckles."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WATER = (ROOT / "shaders/vulkan/water_geom.frag.slang").read_text(encoding="utf-8")


def test_river_flow_call_gone():
    assert "gsRiverSlope(WorldPos" not in WATER
    assert "nearBank" not in WATER


def test_crest_glow_gone():
    assert "float3(0.05, 0.26, 0.25)" not in WATER


def test_whitecap_footprint_faded():
    assert "(1.0 - smoothstep(1.0, 3.0, footprint)) * smoothstep(0.55, 0.8, cap)" in WATER
