// Maps the Options VSync combo (0 Off, 1 On, 2 Fast) to a present mode. Header-only and Vulkan-free so a unit test pins it.
// On is strict FIFO: FIFO_RELAXED presents late frames immediately and tears (top-to-bottom scroll) whenever a frame misses vblank.
#pragma once

namespace mc2::present {

enum class Mode { Fifo, Mailbox, Immediate, LatestReady };

// LatestReady (VK_KHR_present_mode_fifo_latest_ready) shows the newest finished frame at each refresh and never tears; AMD on Windows has it and no mailbox.
inline Mode chooseMode(int vsync, bool haveMailbox, bool haveImmediate, bool haveLatestReady = false) {
    if (vsync == 1) return Mode::Fifo;
    if (vsync == 2 && haveLatestReady) return Mode::LatestReady;
    if (vsync == 2) return haveMailbox ? Mode::Mailbox : haveImmediate ? Mode::Immediate : Mode::Fifo;
    return haveImmediate ? Mode::Immediate : haveMailbox ? Mode::Mailbox : Mode::Fifo;
}

}  // namespace mc2::present
