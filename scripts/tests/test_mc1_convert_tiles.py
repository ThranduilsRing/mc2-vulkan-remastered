from __future__ import annotations

import json
import os
import re
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.mc1_convert import tiles
from tools.mc1_convert.dat import read_dat
from tools.mc1_convert.elv import NO_OVERLAY, read_elv
from tools.mc1_convert.fst import Mc1Fst

INSTALL = Path(os.environ.get("MC1_INSTALL", "A:/Games/MechCommander"))
FAMILIES_JSON = REPO_ROOT / "tools" / "mc1_convert" / "tile_families.json"
PAK = INSTALL / "DATA" / "TILES" / "TILES90.PAK"

needs_install = pytest.mark.skipif(
    not (PAK.is_file() and (INSTALL / "TERRAIN.FST").is_file()),
    reason="MC1 install not present",
)


@pytest.fixture(scope="module")
def terrain():
    return Mc1Fst.open(INSTALL / "TERRAIN.FST")


@pytest.fixture(scope="module")
def palette(terrain):
    return tiles.palette_from_tga(terrain.read("data/terrain/m0101.tga"))


@pytest.fixture(scope="module")
def packets():
    return tiles.load_tile_packets(PAK)


def test_classify_rgb_rules():
    assert tiles.classify_rgb((55, 63, 31), 0.0) == "forest"
    assert tiles.classify_rgb((70, 64, 33), 0.0) == "grass"
    assert tiles.classify_rgb((85, 63, 36), 0.0) == "dirt"
    assert tiles.classify_rgb((93, 86, 74), 0.0) == "concrete"
    assert tiles.classify_rgb((100, 90, 74), 0.0) == "sand"
    assert tiles.classify_rgb((95, 77, 57), 0.0) == "rock"
    assert tiles.classify_rgb((43, 59, 70), 0.9) == "water"
    assert tiles.classify_rgb((200, 200, 205), 0.0) == "snow"


def test_decode_tile_rejects_tiny_packet():
    assert tiles.decode_tile(b"") is None


def test_write_png_signature(tmp_path):
    out = tmp_path / "x.png"
    tiles.write_png(out, 2, 1, bytes([255, 0, 0, 0, 255, 0]))
    assert out.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"


@needs_install
def test_decode_known_packet(packets):
    tile = tiles.decode_tile(packets[79].data)  # m0101's most used tile: grass
    assert tile is not None
    assert tile.height == 130 and 200 <= tile.width <= 232
    widths = [len(r) for r in tile.rows]
    assert widths[0] < widths[65] > widths[-1]  # iso diamond: wide in the middle


@needs_install
def test_overlay_packet_is_not_a_ground_tile(packets):
    assert tiles.decode_tile(packets[3338].data) is None
    assert packets[41].storage == 7  # the "no overlay" id is an empty packet


@needs_install
def test_m0101_top_tiles_are_plausible_ground(terrain, palette, packets, tmp_path):
    elv = read_elv(terrain.read("data/terrain/m0101.elv"))
    use = {}
    for v in elv.vertices:
        use[v.tile] = use.get(v.tile, 0) + 1
    top = sorted(use, key=lambda t: -use[t])[:40]
    assert top[0] == 79
    decoded = [tiles.decode_tile(packets[t].data) for t in top]
    assert all(tile is not None for tile in decoded)
    fams = {}
    for t, tile in zip(top, decoded):
        mean, water, _ = tiles.tile_stats(tile, palette)
        fams[t] = tiles.classify_rgb(mean, water)
    assert fams[79] in ("grass", "forest")
    assert fams[3204] == "water"  # tiles 3204-3207 are open water on m0101
    assert sum(f in ("grass", "forest", "dirt", "water") for f in fams.values()) >= 38
    atlas = tmp_path / "atlas.png"
    assert tiles.render_atlas(atlas, decoded, palette) == 40
    assert atlas.stat().st_size > 20000  # non-blank


@needs_install
def test_elv_overlay_field_matches_tile_art(terrain):
    elv = read_elv(terrain.read("data/terrain/m0101.elv"))
    assert elv.at(0, 0).overlay == NO_OVERLAY and not elv.at(0, 0).has_overlay
    assert any(v.has_overlay for v in elv.vertices)


def test_json_schema():
    doc = json.loads(FAMILIES_JSON.read_text(encoding="utf-8"))
    assert doc["schema"] == 1
    fams = set(doc["families"])
    assert fams == set(tiles.FAMILIES)
    assert doc["class0"]["verdict"] == "void_outside_playable_diamond"
    assert doc["classes"]["0"]["family"] == "void"
    for cls, row in doc["classes"].items():
        assert row["family"] in fams, cls
        assert row["vertices"] > 0
    for t, fam in doc["tile_overrides"].items():
        assert fam in fams and t in doc["tiles"]
    for row in doc["tiles"].values():
        assert row["family"] in fams and len(row["rgb"]) == 3
    for t, row in doc["overlays"].items():
        assert {"label", "confidence", "why", "vertices", "maps"} <= set(row)
    assert len(doc["coverage_percent"]) == 43
    for stem, cov in doc["coverage_percent"].items():
        assert abs(sum(cov.values()) - 100.0) < 0.6, stem


@needs_install
def test_every_class_on_43_maps_has_a_family(terrain):
    doc = json.loads(FAMILIES_JSON.read_text(encoding="utf-8"))
    stems = tiles.campaign_terrain_stems(INSTALL)
    assert len(stems) == 43
    used = set()
    for stem in stems:
        used |= {v.cls for v in read_dat(terrain.read(f"data/terrain/{stem}.dat")).vertices}
    assert used and all(str(c) in doc["classes"] for c in used)
    assert set(doc["coverage_percent"]) == set(stems)


@needs_install
def test_class0_is_the_void_outside_the_diamond(terrain):
    # Planner suspicion (class 0 = playable middle) checked and refuted: class 0 is
    # the area outside the playable iso diamond, so passability.json is right.
    for stem in ("m0101", "m0203"):
        dat = read_dat(terrain.read(f"data/terrain/{stem}.dat"))
        side = dat.width
        half = side / 2
        inside = outside = 0
        for i, v in enumerate(dat.vertices):
            if v.cls:
                continue
            r, c = divmod(i, side)
            if abs(r + 0.5 - half) + abs(c + 0.5 - half) <= half:
                inside += 1
            else:
                outside += 1
        assert inside <= 2 * side and outside > 10 * inside, stem


def test_overlay_sprites_from_above(palette):
    art = tiles.OverlayArt(INSTALL, palette)
    assert [d for d, on in art.arms(3390).items() if on] == [(1, 0), (-1, 0)]      # low wall along the rows
    assert art.arms(3496) == art.arms(3390) == art.arms(3458)                     # tall wall and fence, same shape
    assert all(art.canopy(3338)) and art.canopy(3436) == [True] * 3 + [False] * 6
    rgb, alpha = art.ground(3534, 17)                                              # a straight road
    assert rgb.shape == (17, 17, 3) and 0.1 <alpha.mean() < 0.9
