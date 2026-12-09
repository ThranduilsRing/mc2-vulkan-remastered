"""Terrain biomes: a mission's <mission>.biome.fit names a set, the set file exists and every file it names ships (TERRAIN-BIOME)."""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
import deploy_payload  # noqa: E402


def _fields(path):
    return dict(re.findall(r'^\w+ (\w+) = "?([^"\r\n]+?)"?\s*$', path.read_text(encoding='utf-8'), re.M))


def test_every_mission_biome_names_an_existing_shipped_set():
    shipped = set(deploy_payload.GAME_DATA_PAYLOAD) | set(deploy_payload.TERRAIN_LAYER_PAYLOAD)
    named = 0
    for side in (ROOT / 'data/missions').glob('*.biome.fit'):
        biome = _fields(side).get('Biome')
        if not biome:
            continue
        named += 1
        sidecar = f'data/biomes/{biome}.fit'
        assert (ROOT / sidecar).is_file() and sidecar in shipped, sidecar
        assert f'data/missions/{side.name}' in shipped, side.name
    assert named >= 2


def test_biome_sets_carry_tints_and_a_shipped_cliff_rock_pair():
    shipped = set(deploy_payload.TERRAIN_LAYER_PAYLOAD)
    in_payload = set(deploy_payload.GAME_DATA_PAYLOAD)
    for biome in (ROOT / 'data/biomes').glob('*.fit'):
        if f'data/biomes/{biome.name}' not in in_payload:
            continue   # owner-pick cliff option sets (nopit, ledge, cliffside) are dev-only until a mission names one (the test above then fails)
        f = _fields(biome)
        assert {'TintRockR', 'TintGrassG', 'TintDirtB'} <= set(f), biome.name
        assert f['CliffAlbedo'] in shipped and f['CliffNra'] in shipped, biome.name


def test_sandstone_is_procedural_and_tileable():
    sys.path.insert(0, str(ROOT / 'tools/mc2texcook'))
    import numpy as np
    import cook_cliff_rock as c
    m = c.gen_sandstone()
    assert 'sandstone' in c.PROCEDURAL and m['disp'].shape == (c.SIZE, c.SIZE)
    for key in ('diff', 'disp'):   # the wrap seam must be no harder than an interior step
        a = m[key].astype(np.float32)
        seam = np.abs(a[0] - a[-1]).mean()
        interior = np.abs(a[1:] - a[:-1]).mean()
        assert seam < interior * 3 + 0.01, key
