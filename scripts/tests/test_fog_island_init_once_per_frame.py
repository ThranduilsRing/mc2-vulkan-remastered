"""finishWorldLighting calls runVkPostFogNative twice a frame (inject, then full); both reach the island init block. A build
that failed in the first call must not be attempted and counted again by the second: onIslandInitFailure allows one transient
Retry, and a same-frame second count made it Degrade (fog off for the process)."""
import re
from pathlib import Path

SRC = (Path(__file__).resolve().parents[2] / "GameOS/gameos/vulkan_post_fog_native.cpp").read_text(encoding="utf-8", errors="replace")


def test_fog_init_failure_is_counted_once_per_frame():
    start = SRC.index("bool gosPostProcess::runVkPostFogNative")
    block = SRC[SRC.index("if (!s->inited || s->width != width_", start):]
    block = block[:block.index("build_state(s, width_, height_)")]
    assert re.search(r"if \(s_fogInitFailedFrame == initFrame\) return false;", block), "skip the init attempt already failed this frame"
    tail = SRC[SRC.index("build_state(s, width_, height_)", start):]
    assert tail.index("s_fogInitFailedFrame = initFrame;") < tail.index("onIslandInitFailure("), "record the failed frame before the policy counts it"
