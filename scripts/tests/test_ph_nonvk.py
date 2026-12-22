"""ph_nonvk: every spelling of the MC2_VULKAN_ISLAND definition is removed and the macro is explicitly undefined."""
from __future__ import annotations

import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "phase"))
import ph_nonvk  # noqa: E402

BASE = "cl.exe /nologo {d} /std:c++latest /Fofoo.obj /Fdfoo.pdb -c x/src.cpp"


@pytest.mark.parametrize("d", ["-DMC2_VULKAN_ISLAND", "-DMC2_VULKAN_ISLAND=1", "/DMC2_VULKAN_ISLAND",
                               "/DMC2_VULKAN_ISLAND=1", "-D MC2_VULKAN_ISLAND", "/D MC2_VULKAN_ISLAND=1",
                               "/D\"MC2_VULKAN_ISLAND=1\""])
def test_island_definition_forms_are_stripped(d):
    out = ph_nonvk.nonisland_command(BASE.format(d=d))
    assert "MC2_VULKAN_ISLAND" not in out.replace("/UMC2_VULKAN_ISLAND", "")
    assert "/UMC2_VULKAN_ISLAND" in out
    assert "/Zs" in out and "/Fo" not in out and "/Fd" not in out


def test_undefine_comes_after_remaining_defines():
    out = ph_nonvk.nonisland_command(BASE.format(d="-DMC2_VULKAN_ISLAND=1 -DOTHER=1"))
    assert "-DOTHER=1" in out
    assert out.index("/UMC2_VULKAN_ISLAND") > out.index("-DOTHER=1")
    assert out.index("/UMC2_VULKAN_ISLAND") < out.index("-c ")


def test_similarly_named_macro_is_kept():
    out = ph_nonvk.nonisland_command(BASE.format(d="-DMC2_VULKAN_ISLAND_X=1"))
    assert "-DMC2_VULKAN_ISLAND_X=1" in out
