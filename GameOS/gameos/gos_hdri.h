#ifndef GAMEOS_GOS_HDRI_H
#define GAMEOS_GOS_HDRI_H


#include "mc2_czstring.h"
#include <cstdint>
#include <utility>
#include <vector>
#include <string>
#include "../../RenderCore/KtxLoader.h"

// Options snapshot on Main; private decode on the single prewarm worker.
// Provider bytes are supplied on Main before submission, preserving File/FST precedence.
struct HdriDecodeInput {
    std::string path;
    std::optional<RenderCore::KtxImage> cooked;
    std::vector<unsigned char> exr;
    int cap = 1024;
    bool lowCost = false;
};
HdriDecodeInput snapshotHdriSource(mc2::czstring path);
bool decodeHdriSnapshot(HdriDecodeInput input, float* sunAz, bool* sunValid, struct HdriCpuImage* image);

// Retain decoded HDRI bytes and the authored sun azimuth; no context or GPU object is required.
bool decodeHdriSource(mc2::czstring path, float* outSunAzGL, bool* outSunValid, struct HdriCpuImage* outCpu);

// Start decoding the default menu sky on the prewarm worker now, so the first frame adopts it instead of waiting for it.
// WHY: the menu sky decode is seconds of CPU; started at the first frame it blocks the intro, started during engine init it overlaps the load zones.
void gos_PrefetchDefaultSky();
// The same for the mission sky as soon as its number is known (mission file or save): the decode runs while the rest of the load does.
void gos_PrefetchSkyNumber(int skyNumber);
// True when the file (or its cooked .ktx2 sidecar) is present in the provider ladder.
bool hdriSourceAvailable(mc2::czstring path);
// The prefetch itself: false when one is already pending.
bool prefetchHdriSource(mc2::czstring path);

// The decoded HDRI as supplied to native residency, mip 0 first.
struct HdriCpuImage {
    enum class Format { Rgba16f, Bc6hUfloat, Bc6hSfloat };
    Format format = Format::Rgba16f;
    std::vector<std::vector<uint8_t>> levels;   // RGBA16F: w*h*8 bytes per level; BC6H: every authored mip. Empty once the card has the image (dropped)
    std::vector<std::pair<int, int>> dims;       // width, height per level
    std::vector<size_t> levelBytes;              // byte size of every level, kept after `levels` is dropped
    std::string sourcePath;                      // the file really decoded (the tier that won), read again by a late reader
    uint64_t generation = 0;                     // set by the owner, bumps on every (re)load; 0 = empty
    bool dropped() const { return levels.empty() && !dims.empty(); }
};

// The card has the sky image of `generation`: free the CPU levels (current generation only). Returns the bytes freed.
size_t gos_DropHdriCpuLevels(uint64_t generation);
// A late reader of a dropped image: decodes the same file again into `out` (not kept) and checks format, sizes against the kept ones.
// False with `reason` set when the file is gone or does not match. Main thread only (decodeHdriSource shares state with the prefetch).
bool gos_ReloadHdriLevels(const HdriCpuImage& kept, std::vector<std::vector<uint8_t>>& out, const char*& reason);

// The CPU copy of the current sky HDRI (owned by the post-process object); null when there is none (no HDRI, or the
// copy was not requested because no Vulkan consumer is armed).
const HdriCpuImage* gos_GetHdriCpuImage();

#endif  // GAMEOS_GOS_HDRI_H
