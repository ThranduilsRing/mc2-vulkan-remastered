"""Source contract: the terrain load prewarm warms the scene-clear command buffers and the planar reflection island's height snapshots.

Each of the three scene-clear slot command buffers cost 5-7 ms at its first vkBeginCommandBuffer (frames 1-3), and the reflection island re-ran
snapshot_visual_height (3 ms) in frame 3 because only the main island was snapshotted at load.
"""
from pathlib import Path

GAMEOS = Path(__file__).resolve().parents[2] / "GameOS" / "gameos"


def _run():
    return (GAMEOS / "vulkan_terrain_island_run.cpp").read_text(encoding="utf-8")


def test_prewarm_warms_command_buffers_after_patch_meshes():
    body = _run().split("int mc2_vk_terrain_island_prewarm(", 1)[1]
    assert body.index("warm_patch_meshes(s, feed)") < body.index("warm_command_buffers(s, w, h)")


def test_command_buffer_warm_records_a_real_clear_and_waits():
    body = _run().split("static void warm_command_buffers(", 1)[1].split("extern \"C\"", 1)[0]
    assert "vkBeginCommandBuffer" in body
    assert "record_scene_clear(" in body
    assert 'waitIdle("terrain_clear_warm")' in body


def test_planar_prewarm_snapshots_height_cement_and_visual_height():
    body = _run().split("prewarmTerrain(", 1)[1]
    assert "snapshot_height(s,feed)" in body.replace(" ", "") or "snapshot_height(s, feed)" in body
    assert "snapshot_cement(" in body
    assert "snapshot_visual_height(" in body
