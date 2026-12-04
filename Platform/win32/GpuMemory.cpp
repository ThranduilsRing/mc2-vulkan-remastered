#include "../GpuMemory.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi1_4.h>
#include <cstring>

namespace mc2::platform {
namespace {
// Match the actual native adapter when its LUID is available.
const char* g_adapterRule = "unresolved";                    // "luid", "most_dedicated" (the driver gave no LUID) or "most_dedicated_luid_unmatched": which rule picked the DXGI adapter (printed once by log())

// The DXGI adapter the engine renders on, found once; queried per call. Matched by LUID to the Vulkan device or the GL context's device; when the
// driver gives no LUID the adapter with the most dedicated memory (the discrete GPU on a desktop with an iGPU) is used, which is wrong on a host with two
// discrete GPUs where the engine runs on the smaller one.
IDXGIAdapter3* dxgiAdapter(AdapterLuid queryLuid) {
    static IDXGIAdapter3* adapter = nullptr;
    static bool tried = false;
    if (tried) return adapter;
    tried = true;
    HMODULE dll = LoadLibraryA("dxgi.dll");
    if (!dll) return nullptr;
    using CreateFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto create = reinterpret_cast<CreateFactory1>(GetProcAddress(dll, "CreateDXGIFactory1"));
    IDXGIFactory1* factory = nullptr;
    if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return nullptr;
    uint8_t luid[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    const bool haveLuid = queryLuid(luid);
    // One pass over the DXGI adapters. By LUID it takes the adapter the engine renders on; otherwise the one with the most dedicated memory.
    auto pass = [&](bool byLuid) {
        SIZE_T best = 0;
        for (UINT i = 0;; ++i) {
            IDXGIAdapter1* a = nullptr;
            if (factory->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 d{};
            a->GetDesc1(&d);
            IDXGIAdapter3* a3 = nullptr;
            const bool takeIt = byLuid ? std::memcmp(&d.AdapterLuid, luid, sizeof(luid)) == 0 : (d.DedicatedVideoMemory >= best);
            if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && takeIt &&
                SUCCEEDED(a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) && a3) {
                if (adapter) adapter->Release();
                adapter = a3;
                best = d.DedicatedVideoMemory;
            }
            a->Release();
        }
    };
    if (haveLuid) pass(true);
    g_adapterRule = "luid";
    if (!adapter) {
        // No LUID from the driver, or one that names no DXGI adapter (a remote session, WARP): report the most dedicated adapter and say which case it was.
        pass(false);
        g_adapterRule = haveLuid ? "most_dedicated_luid_unmatched" : "most_dedicated";
    }
    factory->Release();
    return adapter;
}

}

GpuMemory QueryGpuMemory(AdapterLuid queryLuid, bool usageOnly) {
    GpuMemory s;
    IDXGIAdapter3* a = dxgiAdapter(queryLuid);
    if (!a) return s;
    DXGI_ADAPTER_DESC d{};
    if (!usageOnly && SUCCEEDED(a->GetDesc(&d))) s.dedicated = static_cast<int64_t>(d.DedicatedVideoMemory);
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (SUCCEEDED(a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
        s.usage = static_cast<int64_t>(info.CurrentUsage);
        s.budget = static_cast<int64_t>(info.Budget);
    }
    return s;
}

const char* GpuAdapterRule() { return g_adapterRule; }
}
