#pragma once
#include <cstdint>

namespace mc2::platform {
using AdapterLuid = bool (*)(std::uint8_t (&)[8]);
struct GpuMemory {
    std::int64_t dedicated = -1, usage = -1, budget = -1;
};
GpuMemory QueryGpuMemory(AdapterLuid queryLuid, bool usageOnly = false);
const char* GpuAdapterRule();
}
