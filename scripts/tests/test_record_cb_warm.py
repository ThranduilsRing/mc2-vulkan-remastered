"""Source contract: the load prewarm gives every frame slot's record lane a begun/ended command buffer, then resets the pools.

The first vkBeginCommandBuffer of a record command buffer cost 8-9 ms inside mission frame 3 (rt.begin under dsp.rtRecordFrame). The warm must cover the
current slot too, so it idles the device and resets every slot's pools afterwards; otherwise the warmed buffer would be reused in the executable state.
"""
from pathlib import Path

GAMEOS = Path(__file__).resolve().parents[2] / "GameOS" / "gameos"


def test_warm_covers_every_slot_and_resets_after_idle():
    body = (GAMEOS / "vulkan_context.cpp").read_text(encoding="utf-8").split("void VulkanContext::warmRecordCommandBuffers()", 1)[1]
    body = body.split("void VulkanContext::drainDeferred", 1)[0]
    assert "for (uint32_t s = 0; s < kMaxFramesInFlight; ++s)" in body
    assert "vkBeginCommandBuffer" in body and "vkEndCommandBuffer" in body
    assert body.index('waitIdle("record_cb_warm")') < body.index("recordPools_.beginFrame(")
    assert "vkResetCommandPool" in body


def test_terrain_prewarm_calls_the_record_cb_warm():
    run = (GAMEOS / "vulkan_terrain_island_run.cpp").read_text(encoding="utf-8")
    body = run.split("int mc2_vk_terrain_island_prewarm(", 1)[1]
    assert "warmRecordCommandBuffers()" in body
    hdr = (GAMEOS / "vulkan_context.h").read_text(encoding="utf-8")
    assert "void warmRecordCommandBuffers();" in hdr


def test_other_process_snapshot_is_not_taken_in_a_plain_run():
    """The process enumeration cost ~30 ms in the first window frame; only a HITCH diagnosis may take it."""
    text = (GAMEOS / "gos_smoke.cpp").read_text(encoding="utf-8")
    assert 's_otherMc2 = mc2_diag::tagRequested("HITCH") ? otherMc2Count().value_or(-1) : -1;' in text
