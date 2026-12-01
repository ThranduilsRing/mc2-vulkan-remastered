#include "Platform/DisplayHdr.hpp"
#include "../../GameOS/gameos/vk_surface_format.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_properties.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cmath>
namespace mc2::platform {
DisplayHdr QueryDisplayHdr(SDL_Window* window, DisplayHdr previous, bool refresh) {
    const SDL_PropertiesID props = window ? SDL_GetWindowProperties(window) : 0;
    HWND hwnd = props ? static_cast<HWND>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr)) : nullptr;
    if (!hwnd) return {};
    const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!refresh && previous.cached && previous.monitor == monitor) return previous;
    DisplayHdr result;
    result.monitor = monitor;
    HMODULE dll = LoadLibraryW(L"dxgi.dll");
    if (!dll) return result;
    {
        using Microsoft::WRL::ComPtr;
        using CreateFactory = HRESULT (WINAPI*)(REFIID, void**);
        const auto create = reinterpret_cast<CreateFactory>(GetProcAddress(dll, "CreateDXGIFactory1"));
        ComPtr<IDXGIFactory1> factory;
        if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf())))) {
            for (UINT i = 0; ; ++i) {
                ComPtr<IDXGIAdapter1> adapter;
                if (factory->EnumAdapters1(i, adapter.GetAddressOf()) != S_OK) break;
                for (UINT j = 0; ; ++j) {
                    ComPtr<IDXGIOutput> output;
                    if (adapter->EnumOutputs(j, output.GetAddressOf()) != S_OK) break;
                    ComPtr<IDXGIOutput6> output6;
                    DXGI_OUTPUT_DESC1 desc{};
                    if (SUCCEEDED(output.As(&output6)) && SUCCEEDED(output6->GetDesc1(&desc)) &&
                        desc.Monitor == monitor) {
                        result.enabled = mc2vk::windowsHdrFromColorSpace(static_cast<uint32_t>(desc.ColorSpace), true) == mc2vk::WindowsHdrState::On;
                        result.cached = true;
                        if (std::isfinite(desc.MaxLuminance) && desc.MaxLuminance > 0.0f)
                            result.peakNits = desc.MaxLuminance;
                    }
                }
            }
        }
    }
    FreeLibrary(dll);
    return result;
}
}
