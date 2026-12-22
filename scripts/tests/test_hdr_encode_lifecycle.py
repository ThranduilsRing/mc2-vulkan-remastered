"""Source contract: HDR presentation must be ready before mission prewarm."""
from pathlib import Path
import re

SOURCE = Path(__file__).resolve().parents[2] / "GameOS/gameos/engine_present_vk.cpp"


def body(source, signature):
    start = source.index("{", source.index(signature))
    depth = 1
    end = start + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start + 1:end - 1]


def test_swapchain_shared_images_create_encode_before_present():
    source = SOURCE.read_text(encoding="utf-8")
    shared = body(source, "bool buildSharedImage(")
    assert "ensureHdrEncode(s)" in shared
    assert shared.index("s.imgW = w") < shared.index("ensureHdrEncode(s)")
    assert "if (!ensureHdrEncode(s))" in shared
    init = body(source, "bool EnginePresentVk::init(")
    assert "buildSharedImage(s," in init
    frame = body(source, "bool EnginePresentVk::presentFrameBody(")
    assert "(s.hdr && !prewarmPipelines())" not in frame


def test_frame_encode_reads_are_guarded_with_sdr_fallback():
    source = SOURCE.read_text(encoding="utf-8")
    frame = body(source, "bool EnginePresentVk::presentFrameBody(")
    assert "ensureHdrEncode(s)" not in frame  # never create a plain pipeline while recording
    guard = re.search(r"const bool encodeReady = (.*?);", frame, re.S)
    assert guard, "missing frame encode readiness guard"
    condition = guard.group(1)
    for resource in ("encodePass", "encodePipe", "encodeSet", "encodeLayout"):
        assert f"s.{resource}" in condition
    assert "imageIndex < s.encodeFrames.size()" in condition
    assert "s.encodeFrames[imageIndex]" in condition
    assert condition.index("imageIndex <") < condition.index("s.encodeFrames[imageIndex]")
    encoded = body(frame, "if (encodeReady)")
    for resource in ("encodeFrames", "encodePipe", "encodeSet"):
        reads = re.findall(rf"s\.{resource}\b", frame)
        guarded = re.findall(rf"s\.{resource}\b", condition + encoded)
        assert len(reads) == len(guarded), f"unguarded {resource} read"
    assert "[HDR_OUTPUT v1] encode_missing fallback=sdr" in frame
    assert "if (s.hdr && !encodeReady)" in frame
    assert "static bool logged" in body(frame, "if (s.hdr && !encodeReady)")
    assert re.search(r"if \(encodeReady\).*?\} else \{.*?vkCmdBlitImage", frame, re.S)
    assert "encodeReady ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_TRANSFER_BIT" in frame


def test_windows_hdr_query_is_shared_cached_and_refreshed_at_toggle():
    source = SOURCE.read_text(encoding="utf-8")
    query = body(source, "void queryDisplayHdr(")
    assert "mc2::platform::QueryDisplayHdr(s.outputWindow" in query
    assert "s.windowsHdr = !result.cached ? WindowsHdrState::Unknown" in query
    platform = (SOURCE.parents[2] / "Platform/win32/DisplayHdr.cpp").read_text(encoding="utf-8")
    assert "!refresh && previous.cached && previous.monitor == monitor" in platform
    assert "desc.Monitor == monitor" in platform
    assert platform.count("GetDesc1(") == 1
    assert source.count("GetDesc1(") == 0
    build = body(source, "bool buildSwapchain(")
    assert build.index("queryDisplayHdr(s, true)") < build.index("decideHdr(")
    assert "s.windowsHdr, surfaceOffersHdr" in build
    frame = body(source, "bool EnginePresentVk::presentFrameBody(")
    assert "displayChanged.exchange(false, std::memory_order_relaxed)" in frame
    assert "SDL_GetTicks() - s.hdrQueryTicks >= 500" in frame
    assert "if (changed && previous == VK_SUCCESS) previous = VK_SUBOPTIMAL_KHR" in frame
    assert frame.index("queryDisplayHdr(s, true)") < frame.index("decideHdr(")
    assert frame.count("queryDisplayHdr(") == 1
    assert "s.sharedImg.format != s.presentFmt" in frame
    assert "!buildSharedImage(s, drawableW, drawableH, reason) || !prewarmPipelines()" in frame


def test_display_notifications_reach_worker_before_focus_filter():
    source = (SOURCE.parent / "gameosmain.cpp").read_text(encoding="utf-8")
    pump = body(source, "void process_events(")
    for trigger in ("SDL_EVENT_DISPLAY_FIRST", "SDL_EVENT_WINDOW_MOVED", "SDL_EVENT_WINDOW_DISPLAY_CHANGED"):
        assert trigger in pump
    assert "WatchDisplayChanges(mc2vk::notifyDisplayChanged)" in pump
    native = (SOURCE.parents[2] / "Platform/win32/GameStartup.cpp").read_text(encoding="utf-8")
    assert "SDL_SetWindowsMessageHook(onDisplayMessage, &callback)" in native
    assert "if (event->message == WM_DISPLAYCHANGE)" in native
    assert "(*static_cast<void (**)()>(userdata))();" in native
    assert pump.index("mc2vk::notifyDisplayChanged()") < pump.index("if (g_focus_lost")


def test_each_input_event_has_one_route_and_developer_keys_come_first():
    # Spaces dropped, so the check reads the calls and their order, not how the routing code is laid out.
    source = "".join((SOURCE.parent / "gameosmain.cpp").read_text(encoding="utf-8").split())
    for handler in ("handleMouseMotion", "handleMouseButton", "handleMouseWheel", "handleKeyEvent"):
        assert source.count(f"input::{handler}(&event)") == 1, handler
    assert source.count("handle_key_down(&event.key)") == 1
    assert source.index("handle_key_down(&event.key)") < source.index("input::handleKeyEvent(&event)")
    pump = body(source, "voidprocess_events(")
    routed = min(pump.find(call) for call in ("route_event(event)", "handle_key_down(&event.key)") if call in pump)
    assert pump.index("if(g_focus_lost") < routed
