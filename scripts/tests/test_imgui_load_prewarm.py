"""Source contract: the ImGui Vulkan backend (font texture, queue-idle wait) is prepared by the load prewarm, not by the first gameplay frame.

Left to the first main-loop GuiRuntime::NewFrame it cost ~24 ms of mission-start frame 1.
"""
from pathlib import Path

GAMEOS = Path(__file__).resolve().parents[2] / "GameOS" / "gameos"


def test_load_prewarm_prepares_imgui_vulkan():
    infra = (GAMEOS / "vk_render_infra.cpp").read_text(encoding="utf-8")
    assert 'warm("imgui",mc2_vk_imgui_prewarm)' in infra
    present = (GAMEOS / "engine_present_vk.cpp").read_text(encoding="utf-8")
    assert 'extern "C" int mc2_vk_imgui_prewarm' in present
    body = present.split('extern "C" int mc2_vk_imgui_prewarm', 1)[1].split("}", 1)[0]
    assert "ImGui::GetCurrentContext()" in body
    assert "prepareImguiVulkanFrame()" in body
