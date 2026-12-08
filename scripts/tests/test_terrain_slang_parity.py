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
