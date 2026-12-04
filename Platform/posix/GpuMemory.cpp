#include "../GpuMemory.hpp"
namespace mc2::platform {
GpuMemory QueryGpuMemory(AdapterLuid, bool) { return {}; }
const char* GpuAdapterRule() { return nullptr; }
}
