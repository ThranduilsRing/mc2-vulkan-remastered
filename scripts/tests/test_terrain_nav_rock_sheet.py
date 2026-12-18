"""TERRAIN-02.1: the navigable-rock owner-pick sheet. MC2_TERRAIN_NAV_ROCK (default 0 = shipped) selects a sheet column: 1 = mat0
stronger (the continuation-3 fallback), 2..5 = a CC0 ground-rock candidate cooked by cook_cliff_rock.py and stacked as concrete-detail
layers 4/5. Static checks: default off and the off path untouched, the four candidates have CC0 provenance and are never cooked or
selected as the cliff rock by default, the loader and UBO agree on file names and the 4/5 layer slots."""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
COOKER = ROOT / "tools/mc2texcook/cook_cliff_rock.py"
PROVENANCE = ROOT / "tools/mc2texcook/cliff_rock_provenance.json"
IMAGES = ROOT / "GameOS/gameos/vulkan_terrain_island_images.cpp"
RUN = ROOT / "GameOS/gameos/vulkan_terrain_island_run.cpp"
CACHE = ROOT / "GameOS/gameos/vulkan_terrain_cache.cpp"
UBO = ROOT / "RenderCore/gpu_abi/GpuTerrainFrameUBO.h"
CLIFF = ROOT / "shaders/vulkan/terrain/terrain_cliff_material.slang"
NAV = {"nav_trail": "trail", "nav_rg02": "rg02", "nav_rg03": "rg03", "nav_riverbed": "riverbed"}


def _gate():
    gates = json.loads((ROOT / "Gates/gate_table.json").read_text(encoding="utf-8"))
    rows = gates["gates"] if isinstance(gates, dict) and "gates" in gates else gates
    return next(g for g in rows if g.get("name") == "MC2_TERRAIN_NAV_ROCK")


def _cooker_source():
    return COOKER.read_text(encoding="utf-8")


def test_gate_defaults_to_the_shipped_rock():
    g = _gate()
    assert g["kind"] == "Int" and g["default"] == 0
    assert g["range"] == {"lo": 0, "hi": 5, "clamp": True}
    assert g["smokePassthrough"] and g["verified"]


def test_candidates_are_option_only_and_never_the_cliff_rock():
    src = _cooker_source()
    assert re.search(r'NAV_SETS = \("nav_trail", "nav_rg02", "nav_rg03", "nav_riverbed"\)', src)
    assert "+ NAV_SETS" in src.split("OPTION_SETS =", 1)[1].splitlines()[0]   # not in the deploy default --sets
    assert re.search(r'targets = \[\("nav_rock_%s_ah\.ktx2" % name\[4:\]', src)
    assert "if name == a.select and name not in NAV_SETS:" in src


def test_candidates_have_cc0_provenance():
    sets = json.loads(PROVENANCE.read_text(encoding="utf-8"))["sets"]
    for name in NAV:
        assert name in sets, name
        assert sets[name]["licence"] == "CC0 1.0" and sets[name]["source_url"].startswith("https://polyhaven.com/a/")


def test_loader_file_names_match_the_cooker():
    images = IMAGES.read_text(encoding="utf-8")
    for short in NAV.values():
        assert f'"data/terrain_layers/nav_rock_{short}_ah.ktx2", "data/terrain_layers/nav_rock_{short}_nra.ktx2"' in images, short
    # order in the loader table = gate values 2..5 = NAV order
    order = [images.find(f"nav_rock_{short}_ah") for short in NAV.values()]
    assert order == sorted(order)
    # only on the BC7 path with the cliff rock already stacked; the decode path clears it
    assert "if (array && files.size() == 4) {" in images
    assert "s->concreteDetailPendingNavRock = false;" in images


def test_ubo_and_shader_off_path():
    ubo = UBO.read_text(encoding="utf-8")
    assert re.search(r"int32_t groundRockLook;.*\n\s*int32_t navRockLook;.*\n\s*int32_t _pad\[110\];", ubo)
    run = RUN.read_text(encoding="utf-8")
    assert "u.navRockLook = navSet == 1 ? 1 : (navSet >= 2 && s->navRockPresent) ? 2 : 0;" in run
    assert "u.navRockLook" in CACHE.read_text(encoding="utf-8")   # the material cache rebakes per column
    cliff = CLIFF.read_text(encoding="utf-8")
    body = cliff[cliff.find("void crNavigable("):]
    lines = body.splitlines()
    assert lines[1].strip() == "if (weight <= 0.01) return;"
    assert lines[2].strip().startswith("if (uT.navRockLook != 0) {")
    # the candidate gets only the navigable SLOPE share (pre-plan: mat0 also covers the flat rock colour class); the rest stays mat0
    assert lines[3].strip() == "float slopeShare = min(weight, cliffRockWeight(abs(macroN.z)));"
    assert lines[4].strip() == "crNavigableCandidate(macroN, dx, dy, slopeShare, N, color);"
    assert lines[5].strip() == "weight -= slopeShare;"
    # the shipped body below is unchanged: mat0 rock layer, 0.4 relief
    assert "hexTileGrad(u_matNormalArray, float(MAT_LAYER_ROCK)" in body.split("\n}\n", 1)[0]
    cand = cliff[cliff.find("void crNavigableCandidate("):cliff.find("void crNavigable(")]
    assert "hexTileGrad(u_concreteDetail, 4.0," in cand and "hexTileGrad(u_concreteDetail, 5.0," in cand


def test_cooker_sets_name_real_zip_members():
    src = _cooker_source()
    # parse SETS without importing cv2: evaluate the dict literal only
    start = src.index("SETS = {")
    end = src.index("\n}\n", start) + 2
    ns = {}
    exec(compile(src[start:end], str(COOKER), "exec"), ns)   # noqa: S102 - literal dict from our own tool
    for name in NAV:
        pack, files = ns["SETS"][name]
        assert pack.endswith(".blend.zip")
        assert set(files) == {"diff", "nor", "rough", "disp"}
        assert all(f.startswith("textures/") for f in files.values())
