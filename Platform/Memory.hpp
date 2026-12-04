#pragma once
#include <cstddef>
#include <cstdint>
namespace mc2::platform {
void ProbeStartupMemory();
void* AllocateAlignedCrt(std::size_t size, std::size_t alignment);
void FreeAlignedCrt(void* ptr);
std::size_t CrtAllocationSize(void* ptr);
struct ProcessMemory {
    std::uint64_t workingSet = 0, peakWorkingSet = 0, pagefile = 0, pageFaults = 0;
};
ProcessMemory QueryProcessMemory();
void QuerySystemRam(std::uint64_t& used, std::uint64_t& total);
}
