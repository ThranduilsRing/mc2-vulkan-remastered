"""Pin: the static-prop sun ray takes a footprint-filtered, fractional cutout test (fence shimmer on camera turn, lane 649a)."""
import re
from pathlib import Path

INC = Path(__file__).resolve().parents[2] / "shaders" / "vulkan" / "include"
FILES = ("receiver_sun_shadow.slang", "rt_sun_shadow.slang")


def _text(name):
    return (INC / name).read_text(encoding="utf-8")


def test_cutout_occlusion_is_footprint_filtered():
    for name in FILES:
        t = _text(name)
        body = t[t.index("float sunCutoutOcclusion("):]
        body = body[:body.index("\n}\n")]
        assert "rtSunPixelWorld" in body, name
        assert "SampleGrad" in body and "smoothstep(m.alphaCut - w, m.alphaCut + w, a)" in body, name
        # the cache bake keeps the binary mip-0 test
        assert "#ifdef MC2_RT_SUN_BAKE" in body and "sunAlphaAt(m.albedoLayer, st, alphaOn) >= m.alphaCut" in body, name


def test_ray_commits_only_when_transmittance_is_gone():
    for name in FILES:
        t = _text(name)
        assert "transmittance *= 1.0 - sunCutoutOcclusion(" in t, name
        assert "if (transmittance < 0.02) query.CommitNonOpaqueTriangleHit();" in t, name


def test_ring_sums_fractional_occlusion():
    for name in FILES:
        t = _text(name)
        ring = t[t.index("float rtSunVisibilityRing("):]
        ring = ring[:ring.index("\n}\n")]
        assert "float blocked = 0.0;" in ring and "blocked += rtSunRayOcclusion(" in ring, name
        assert "blocked == 0.0 || blocked == 4.0" in ring, name
        assert "rtSunRayBlocked" not in ring, name
        assert re.search(r"singleRay \? 1\.0 - rtSunRayOcclusion\(g\.origin, g\.L\)", t), name


def test_bake_keeps_the_binary_ray():
    bake = (INC.parent / "rt_terrain_sun_bake.comp.slang").read_text(encoding="utf-8")
    assert "rtSunRayBlocked(o, ring.L)" in bake
    assert "bool rtSunRayBlocked(" in _text("rt_sun_shadow.slang")
