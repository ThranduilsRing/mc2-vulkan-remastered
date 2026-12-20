"""check-binding-slots.py: distinct resources sharing one set/binding must fail even when their semantic role is identical."""
import shutil
import subprocess
import sys
from pathlib import Path

import console_child

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / "scripts" / "check-binding-slots.py"


def _run(root):
    return subprocess.run([sys.executable, str(SCRIPT), "--root", str(root)], capture_output=True, text=True, timeout=300,
                          **console_child.child_kwargs(redirected=True))


def test_second_resource_with_same_role_collides(tmp_path):
    shutil.copytree(REPO / "shaders", tmp_path / "shaders")
    (tmp_path / "GameOS" / "gameos").mkdir(parents=True)
    (tmp_path / "3rdparty" / "smaa").mkdir(parents=True)
    shutil.copy(REPO / "3rdparty" / "smaa" / "SMAA.hlsl", tmp_path / "3rdparty" / "smaa")
    for name in ("vulkan_mech_island.cpp", "CMakeLists.txt"):
        shutil.copy(REPO / "GameOS" / "gameos" / name, tmp_path / "GameOS" / "gameos")
    assert _run(tmp_path).returncode == 0
    vert = tmp_path / "shaders" / "vulkan" / "mech_tier1.vert.slang"
    vert.write_text(vert.read_text(encoding="utf-8") + "\n[[vk::binding(0, 0)]] ConstantBuffer<MechFrameUBO> secondFrame;\n", encoding="utf-8")
    r = _run(tmp_path)
    assert r.returncode == 1 and "same-pass collision" in r.stdout, r.stdout + r.stderr
