"""Static guard: the ground receivers keep the static-mask, ray traced and mover-map shadow terms, and the sun ray traces props and movers.

Lost once in the GL retirement (overlay, decal and vegetation had no RT or mover term) and once in a revert (the mover bit of the sun ray mask).
"""
from pathlib import Path

SHADERS = Path(__file__).resolve().parents[2] / "shaders" / "vulkan"
RECEIVERS = {
    "terrain_tier1.frag": "terrainDynamicShadow",
    "terrain_overlay_tier1.frag": "terrainDynamicShadow",
    "terrain_decal_tier1.frag": "terrainDynamicShadow",
    "vfx_vegetation.frag": "terrainDynamicShadow",
    "screen_shadow_csm.frag": "moverVisibilityEx",
}


def test_ground_receivers_keep_rt_and_mover_terms():
    for name, mover_term in RECEIVERS.items():
        text = (SHADERS / name).read_text(encoding="utf-8")
        assert "rt_sun_shadow.glsl" in text, name
        assert "rtPropSunVisibility(" in text, name
        assert mover_term in text, name


def test_sun_ray_traces_props_and_movers():
    text = (SHADERS / "include" / "rt_sun_shadow.glsl").read_text(encoding="utf-8")
    assert "0x06, worldPos" in text   # kMaskSunTrace = kMaskSunProp | kMaskMover
    assert "sunCutoutKeeps(" in text   # alpha-cutout props (fence, windows) run the alpha test
