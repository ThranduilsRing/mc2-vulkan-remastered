#pragma once
#include <cstdint>
namespace mc2::platform {
struct ProcessMemory {
    std::uint64_t workingSet = 0, peakWorkingSet = 0, pagefile = 0, pageFaults = 0;
};
ProcessMemory QueryProcessMemory();
void QuerySystemRam(std::uint64_t& used, std::uint64_t& total);
}
