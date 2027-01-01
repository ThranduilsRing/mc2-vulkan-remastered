// gos_screenshot.cpp - see gos_screenshot.h.
#include "mc2_czstring.h"
#include "gos_screenshot.h"

#include <cstdio>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <memory>
#include <new>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "gos_visual_capture.h"
#include "player_screenshot.h"
#include "mc2fmt.h"
#include "render_backend_select.h"

extern uint32_t g_mc2RenderFrame;   // the present readbacks are tagged with the render clock

namespace gos { namespace screenshot {

namespace {

// The single pending request (a path string and a function pointer; no handle to release).
Slot g_slot;
mc2::player_screenshot::Writer g_writer;   // the player pictures being written; finishPlayerPng waits for them
std::atomic<bool> g_asyncPng{false};   // the pending request is a player's picture: deliver() writes it off the frame

}  // namespace

bool request(mc2::czstring path, DoneFn done) {
    if (const char* why = g_slot.refusal(path)) {
        mc2::fmt::print_err("[SCREENSHOT v1] request rejected: {}\n", mc2::fmt::safe(why));
        return false;
    }
    return g_slot.begin(path, done, g_mc2RenderFrame);
}

bool requestPlayerPng(mc2::czstring path, DoneFn done) {
    if (g_slot.pending()) return request(path, done);   // refused and logged; the request that waits keeps its own kind
    g_asyncPng = true;   // before the request is visible to the present thread
    if (request(path, done)) return true;
    g_asyncPng = false;
    return false;
}

unsigned long long pendingSince() { return g_slot.requestFrame(); }

bool pending() { return g_slot.pending(); }

void tick() {
    // The present never reached its readback (a failed or declined present, a fallback): free the slot so
    // the next request is not rejected for the rest of the run.
    Slot::Request req;
    if (!g_slot.tick(&req)) return;
    g_asyncPng = false;
    mc2::fmt::print_err("[SCREENSHOT v1] request for {} expired after {:d} frames without a readback\n", mc2::fmt::safe(req.path.c_str()), mc2::fmt::as_u32(Slot::kMaxFramesPending));
    if (req.done) req.done(req.path.c_str(), false, 0, 0);
}

void finishPlayerPng(unsigned int milliseconds) {
    const unsigned int limit = milliseconds > 3000u ? 3000u : milliseconds;
    if (g_writer.waitFor(std::chrono::milliseconds(limit))) return;
    mc2::fmt::print_err("[SCREENSHOT v1] a picture was still being written at exit after {:d} ms; it is left to finish or to be cut off\n", mc2::fmt::as_u32(limit));
}

void deliver(unsigned int w, unsigned int h, const unsigned char* rgba) {
    if (!g_slot.pending()) return;
    const Slot::Request req = g_slot.take();
    const bool asyncPng = g_asyncPng.exchange(false);
    bool ok = false;
    if (!rgba || w == 0 || h == 0 || w > 0xFFFFu || h > 0xFFFFu) {
        mc2::fmt::print_err("[SCREENSHOT v1] readback rejected: {:d}x{:d} pixels={}\n", mc2::fmt::as_u32(w), mc2::fmt::as_u32(h), mc2::fmt::safe(rgba ? "set" : "null"));
    } else if (asyncPng) {
        // A player's picture: the frame is copied here, and the compression and the write run off the frame on one thread of their own
        // (the caller lets one picture at a time in). The file appears under its name only once complete, and never over a file that exists.
        // `done` is what frees the caller's busy flag: it is reported once, also when an allocation fails on either thread.
        const auto reported = std::make_shared<std::atomic<bool>>(false);
        bool started = false;
        try {
        std::vector<unsigned char> copy(rgba, rgba + static_cast<size_t>(w) * h * 4);
        started = g_writer.start([req, w, h, reported, copy = std::move(copy)] {
                // Exclusive create: a name that exists (a clock set back, a second copy of the game) is skipped for the next counter,
                // and a file is never replaced. A failed write leaves what it made: it could also be another copy's file.
                using mc2::player_screenshot::Claim;
                const std::string claimed = mc2::player_screenshot::claimName(req.path, [&](const std::string& name) {
                    std::error_code ec;
                    if (std::filesystem::exists(mc2::player_screenshot::pathFromUtf8(name), ec)) return Claim::exists;
                    errno = 0;
                    if (visual_capture::writePngBottomUpRgba(name.c_str(), w, h, copy.data(), true)) return Claim::created;
                    return errno == EEXIST ? Claim::exists : Claim::failed;   // the name was taken after the check: next name
                });
                const bool written = !claimed.empty();
                const std::string finalPath = written ? claimed : req.path;
                if (written)
                    mc2::fmt::print_err("[SCREENSHOT v1] wrote {} ({:d}x{:d}, png)\n", mc2::fmt::safe(finalPath.c_str()), mc2::fmt::as_u32(w), mc2::fmt::as_u32(h));
                if (!reported->exchange(true) && req.done) req.done(finalPath.c_str(), written, static_cast<int>(w), static_cast<int>(h));
        }, [req, reported] {
            if (!reported->exchange(true) && req.done) req.done(req.path.c_str(), false, 0, 0);
        });
        } catch (const std::bad_alloc&) {}
        if (!started && req.done) req.done(req.path.c_str(), false, 0, 0);
        return;
    } else if (FILE* f = fopen(req.path.c_str(), "wb")) {
        unsigned char header[18] = {};
        header[2] = 2;   // uncompressed true-colour, origin bottom-left
        header[12] = w & 0xFF;
        header[13] = (w >> 8) & 0xFF;
        header[14] = h & 0xFF;
        header[15] = (h >> 8) & 0xFF;
        header[16] = 24;
        std::vector<unsigned char> bgr(static_cast<size_t>(w) * h * 3);
        for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
            bgr[i * 3 + 0] = rgba[i * 4 + 2];
            bgr[i * 3 + 1] = rgba[i * 4 + 1];
            bgr[i * 3 + 2] = rgba[i * 4 + 0];
        }
        ok = fwrite(header, 1, sizeof(header), f) == sizeof(header) && fwrite(bgr.data(), 1, bgr.size(), f) == bgr.size();
        fclose(f);
    } else {
        mc2::fmt::print_err("[SCREENSHOT v1] cannot open {} for writing\n", mc2::fmt::safe(req.path.c_str()));
    }
    if (ok)
        mc2::fmt::print_err("[SCREENSHOT v1] wrote {} ({:d}x{:d}, vk_present, frame {})\n", mc2::fmt::safe(req.path.c_str()), mc2::fmt::as_u32(w), mc2::fmt::as_u32(h), g_mc2RenderFrame);
    if (req.done) req.done(req.path.c_str(), ok, static_cast<int>(w), static_cast<int>(h));
}

}}  // namespace gos::screenshot
