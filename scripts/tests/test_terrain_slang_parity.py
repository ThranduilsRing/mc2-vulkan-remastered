"""GLSL <-> Slang terrain shader parity guard (the GLSL path stays the fallback: MC2_TERRAIN_SLANG=0 or a device without shaderInt64).
Structural only: set-0 bindings, material layer indices, debug-view ids, and the baked-set file list across loader, deploy and pin file."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VK = ROOT / "shaders/vulkan"
GLSL_FILES = [VK / "terrain_tier1.frag", *sorted((VK / "include").glob("*.glsl"))]
SLANG_FILES = [VK / "terrain_tier1_baked.frag.slang", VK / "terrain_baked_detail.slang", *sorted((VK / "terrain").glob("*.slang")),
               VK / "include/terrain_frame_ubo_vk.slang", VK / "include/environment_ubo_vk.slang"]
BAKED_ONLY_BINDINGS = {23}   # the baked ground-detail array exists only on the Slang path


def read(paths):
    return "\n".join(p.read_text(encoding="utf-8") for p in paths)


def with_includes(path, seen=None):
    """The file's text plus every shaders/vulkan/include/*.glsl it pulls in, transitively."""
    seen = set() if seen is None else seen
    if path in seen or not path.exists():
        return ""
    seen.add(path)
    text = path.read_text(encoding="utf-8")
    for name in re.findall(r'#include "(?:[./]*include/)?([\w.]+)"', text):
        text += chr(10) + with_includes(VK / "include" / name, seen)
    return text


def glsl_text():
    return with_includes(VK / "terrain_tier1.frag")


def slang_text():
    # the Slang frag also #includes the shared GLSL helpers (rt_sun_shadow.glsl, ...), which declare their own bindings
    return read(SLANG_FILES) + chr(10) + with_includes(VK / "terrain_tier1_baked.frag.slang")


def test_cliff_pom_short_parity():
    # Compare the actual march, including the early exit and interpolation, across backends.
    def march(path):
        text = (VK / path).read_text(encoding="utf-8")
        assert re.search(r"constant_id(?:\(19\)| = 19\))[^;]*kPomShort = 0;", text)
        body = text.split("mv_cliffParallaxPlane(", 1)[1].split("\n}", 1)[0]
        return " ".join(body.replace("float2", "vec2").replace("lerp(", "mix(").split())

    glsl = march("include/terrain_cliff_material.glsl")
    assert glsl == march("terrain/terrain_cliff_material.slang")
    assert "if (kPomShort != 0 && kCsmDebugMode != 24)" in glsl
    assert "if (dist2 < det * det) return uv;" in glsl
    assert glsl.count("mv_cliffHeight(curUV, marchLod)") == 2
    assert "curDepth >= curH) break;" in glsl
    assert "++pomSteps" in glsl
    # TODO(PERF-59): compare first crossing and UVs on captured grazing rays and wrap seams.


def test_set0_bindings_match():
    glsl = {int(b) for s, b in re.findall(r"set\s*=\s*(\w+)\s*,\s*binding\s*=\s*(\d+)", glsl_text()) if s in ("0", "TERRAIN_RESOURCE_SET")}
    slang = {int(b) for s, b in re.findall(r"set\s*=\s*(\w+)\s*,\s*binding\s*=\s*(\d+)", slang_text()) if s in ("0", "TERRAIN_RESOURCE_SET")}
    slang |= {int(b) for b, s in re.findall(r"vk::binding\(\s*(\d+)\s*,\s*(\d+)\s*\)", slang_text()) if s == "0"}
    assert glsl, "no GLSL set-0 bindings parsed"
    assert glsl <= slang, f"GLSL binds {sorted(glsl - slang)} that the Slang port does not"
    assert slang - glsl <= BAKED_ONLY_BINDINGS, f"Slang binds {sorted(slang - glsl - BAKED_ONLY_BINDINGS)} that the GLSL path lacks"


def test_material_layer_indices_match():
    header = {m[0]: int(m[1]) for m in re.findall(r"^#define\s+(MAT_LAYER_\w+)\s+(\d+)", (ROOT / "shaders/include/terrain_mat_layers.hglsl").read_text(encoding="utf-8"), re.M)}
    slang = {m[0]: int(m[1]) for m in re.findall(r"^#define\s+(MAT_LAYER_\w+)\s+(\d+)", (VK / "terrain_tier1_baked.frag.slang").read_text(encoding="utf-8"), re.M)}
    assert header and slang
    for name, idx in slang.items():
        assert header.get(name) == idx, f"{name}: slang {idx} vs header {header.get(name)}"


def test_debug_view_ids_present_in_slang():
    glsl = {int(n) for n in re.findall(r"kCsmDebugMode\s*==\s*(\d+)", glsl_text())}
    slang = {int(n) for n in re.findall(r"kCsmDebugMode\s*==\s*(\d+)", slang_text())}
    assert glsl, "no GLSL debug ids parsed"
    assert glsl <= slang, f"debug views {sorted(glsl - slang)} exist in GLSL only"


def test_baked_set_names_agree_across_loader_deploy_and_pins():
    loader = re.search(r"kBaked\[10\]\s*=\s*\{([^}]*)\}", (ROOT / "mclib/terrtxm2_load.cpp").read_text(encoding="utf-8"))
    names = {n + ".ktx2" for n in re.findall(r'"(\w+)"', loader.group(1))}
    deploy = set(re.findall(r"data/terrain_layers/baked/(\w+\.ktx2)", (ROOT / "scripts/deploy_payload.py").read_text(encoding="utf-8")))
    pins = {l.split()[1].lstrip("*") for l in (ROOT / "tools/mc2texcook/baked_detail_set.sha256").read_text(encoding="utf-8").splitlines() if l.strip()}
    assert len(names) == 10
    assert names == deploy == pins


def test_deploy_copies_baked_set_only_when_it_matches_the_pins(tmp_path, monkeypatch):
    import hashlib
    import sys
    monkeypatch.syspath_prepend(str(ROOT / "scripts"))
    import deploy_payload as dp
    src, root = tmp_path / "set", tmp_path / "root"
    (root / "tools/mc2texcook").mkdir(parents=True)
    src.mkdir()
    (src / "a.ktx2").write_bytes(b"baked-a")
    pin = hashlib.sha256(b"baked-a").hexdigest()
    (root / dp.BAKED_DETAIL_PINS).write_text(f"{pin} *a.ktx2\n", encoding="utf-8")
    assert dp.ensure_baked_detail(str(root), str(src)) == ["a.ktx2"]
    assert (root / dp.BAKED_DETAIL_DIR / "a.ktx2").read_bytes() == b"baked-a"
    assert dp.ensure_baked_detail(str(root), str(src)) == []                        # already present and matching
    (root / dp.BAKED_DETAIL_DIR / "a.ktx2").write_bytes(b"stale")
    (src / "a.ktx2").write_bytes(b"tampered")
    monkeypatch.setattr(dp, "ALLOW_STOCK_TREES", True)                              # a pin mismatch is a cook failure, softened here
    assert dp.ensure_baked_detail(str(root), str(src)) == []
    assert dp.ensure_baked_detail(str(root), str(tmp_path / "nowhere")) == []       # no source set: soft WARN


# --- shared lighting math: the Slang port must be the GLSL body, token for token (a stale port shipped a different night look) ---
# Mechanical GLSL -> Slang spellings only; anything else that differs is real drift.
_SPELLING = [(r"\bvec([234])\b", r"float\1"), (r"\bivec([234])\b", r"int\1"), (r"\buvec([234])\b", r"uint\1"),
             (r"\bmix\(", "lerp("), (r"\bfract\(", "frac("),
             (r"sampler2D u_localShadowAtlas", "Sampler2D<float4> u_localShadowAtlas"),
             (r"textureGather\(u_localShadowAtlas, uv, 0\)", "u_localShadowAtlas.Gather(uv, 0)")]


def _code(text, spell):
    text = re.sub(r"//[^\n]*", "", text)
    text = re.sub(r"#include\s+\"[^\"]*\"", "", text)
    text = re.sub(r"#(?:ifndef|define|endif)[ \t]*(?:MC2_LIGHT_POOL_ATTENUATION_HGLSL)?(?=\s)", "", text)
    if spell:
        for pat, rep in _SPELLING:
            text = re.sub(pat, rep, text)
    return re.sub(r"\s+", " ", text).strip()


def test_light_pool_attenuation_slang_matches_glsl():
    glsl = (ROOT / "shaders/include/light_pool_attenuation.hglsl").read_text(encoding="utf-8")
    slang = (VK / "terrain/light_pool_attenuation.slang").read_text(encoding="utf-8")
    assert _code(slang, False) == _code(glsl, True), "light_pool_attenuation.slang drifted from shaders/include/light_pool_attenuation.hglsl: diff the two"


def test_terrain_light_pool_slang_carries_main_light_logic():
    glsl = (ROOT / "shaders/include/terrain_light_pool.hglsl").read_text(encoding="utf-8")
    slang = (VK / "terrain/terrain_light_pool.slang").read_text(encoding="utf-8")
    for needle in ("kConedLampGroundGain = 2.5", "poolLights[i]._plPad1,", "plCol *= kConedLampGroundGain"):
        assert needle in glsl and needle in slang, f"terrain_light_pool: {needle!r} missing from one side"
