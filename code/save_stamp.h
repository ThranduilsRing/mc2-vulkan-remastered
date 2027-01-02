#pragma once
// What Mission::openSaveFile accepts in packet 0 and where it finds the section container, shared with the old-saves test
// so a change to either side cannot pass one and fail the other.
#include "save_sections.h"

#include <cstddef>
#include <cstring>
#include <string_view>

// The build's own stamp, a v1 save written by a 0.0.x build carries it. version.h copies it into the runtime variable.
#define MC2_BUILD_SAVE_STAMP "00.06.02.1016"

namespace mc2::save {

// Old readers must reject extended warrior packets before reading their native prefix.
inline constexpr char saveStampV1[] = "MC2SAVE.WQT2";   // v2 saves write saveStampV2

enum class StampKind { None, V1, V2, Build };

// The packet-0 bytes include the terminating NUL, so the size is the stamp length plus one.
inline StampKind classifySaveStamp(const char* bytes, std::size_t size, const char* buildStamp)
{
    if (size == sizeof(saveStampV1) && std::memcmp(bytes, saveStampV1, size) == 0) return StampKind::V1;
    if (size == sizeof(saveStampV2) && std::memcmp(bytes, saveStampV2, size) == 0) return StampKind::V2;
    if (size == std::strlen(buildStamp) + 1 && std::memcmp(bytes, buildStamp, size) == 0) return StampKind::Build;
    return StampKind::None;
}

// The last written packet of a v2 save holds the section container; trailing empty packets do not count.
template <class Packets>
int lastSavedPacket(Packets& file)
{
    int last = file.getNumPackets() - 1;
    while (last > 0 && (file.seekPacket(last) != 0 || file.getPacketSize() <= 0))
        --last;
    return last;
}

// Layout tail: logistics, currentMissionNum (4 bytes), END, sections. The logistics packet is `last - 3`.
template <class Packets>
bool v2TailLooksRight(Packets& file, int last)
{
    char end[4]{};
    return !(last < 5 || file.seekPacket(last - 1) != 0 || file.getPacketSize() != 4 ||
             file.readPacket(last - 1, reinterpret_cast<unsigned char*>(end)) != 4 || std::memcmp(end, "END", 4) != 0 ||
             file.seekPacket(last - 2) != 0 || file.getPacketSize() != 4);
}

}  // namespace mc2::save
