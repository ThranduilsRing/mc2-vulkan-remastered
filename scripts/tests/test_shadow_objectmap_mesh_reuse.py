"""Source contract: an object-window (matrix) change must not rebuild the object-map terrain mesh.

The rebuild of the 2.4 M-index mesh cost ~32 ms of CPU at mission start (post-load caster shape swaps move the window).
Only a height edit or a light-basis change may invalidate it.
"""
from pathlib import Path

SRC = Path(__file__).resolve().parents[2] / "GameOS" / "gameos" / "vulkan_shadow_bake.cpp"


def test_mesh_rebuild_keyed_on_heights_and_basis_only():
    text = SRC.read_text(encoding="utf-8")
    stale = [l for l in text.splitlines() if "terrainIndexCount_ == 0 ||" in l]
    assert len(stale) == 1
    assert "objectHeightVersion_ != store->heightVersion()" in stale[0]
    assert "recordedObjectMatrix_ != objectMatrix_" not in stale[0]
    gate = [l for l in text.splitlines() if "if (heightsStale || !sameBasis)" in l]
    assert len(gate) == 1
    assert "recordedObjectMatrix_ != objectMatrix_" not in gate[0]
    assert "terrainRowsBasis_ = basis_;" in text
