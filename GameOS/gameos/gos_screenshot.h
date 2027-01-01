// gos_screenshot.h - TGA capture of the frame the Vulkan present path shows.
//
// WHAT: a caller queues one TGA request; the present path's readback of the finished frame hands its pixels to deliver(), which writes
// the file and tells the caller through a completion function.
// WHY: the Vulkan readback is the single pixel source the capture harness already trusts and there is no GL framebuffer read, so a run
// on the GL backend rejects the request with a log line and writes no file.
#pragma once

#include "mc2_czstring.h"
#include "gos_screenshot_slot.h"   // DoneFn

namespace gos { namespace screenshot {

// Queue a TGA of the next presented frame. Returns false (and logs why) when a request is already pending, the path is empty, or the
// Vulkan backend is not the one drawing. `done` may be null.
bool request(mc2::czstring path, DoneFn done = nullptr);

// As request, for a player's picture (F12): the readback is copied and written as a PNG on a thread of its own, so `pending()` turns false
// before the file exists and `done` runs on that thread (ok=false, w=h=0 when the request expired without a readback).
bool requestPlayerPng(mc2::czstring path, DoneFn done = nullptr);

// At game end: waits up to 3 s (less if `milliseconds` is less) for a picture already handed to the writer, then lets it go and logs one
// line. Returns at once when none is being written, and may be called again. A request still waiting for its frame is not waited for.
void finishPlayerPng(unsigned int milliseconds);

// True while a request waits for the present readback; the present path reads the frame back when this is true.
bool pending();

// The frame counter at the time of the pending request; the present path hands over only a readback requested at or after it.
unsigned long long pendingSince();

// Once per presented frame: a request still waiting after a bounded number of frames is dropped (one log line, `done` called with !ok)
// so a present that never reads back cannot block every later request.
void tick();

// The present readback's pixels: RGBA8, bottom-up rows (GL orientation). Writes the pending request's file as an uncompressed 24-bit TGA.
void deliver(unsigned int w, unsigned int h, const unsigned char* rgbaBottomUp);

}}  // namespace gos::screenshot
