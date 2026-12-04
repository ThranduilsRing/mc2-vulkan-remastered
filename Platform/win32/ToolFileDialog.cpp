#include "../ToolFileDialog.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shobjidl.h>

namespace fs = std::filesystem;
namespace mc2::platform {
fs::path FileDialogExeDir() {
    wchar_t buf[MAX_PATH] = {0};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n == MAX_PATH) return fs::current_path();
    return fs::path(buf).parent_path();
}

// Generic Win32 IFileOpenDialog picker.
// filterLabel/filterPattern: e.g. L"Textures" / L"*.png;*.ktx2"
// initialDirAbs: absolute path to open in by default; nullptr = system default.
bool PickToolFile(std::string& outPath,
                          const wchar_t* filterLabel,
                          const wchar_t* filterPattern,
                          const wchar_t* initialDirAbs) {
    bool ok = false;
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&dlg)))) {
        COMDLG_FILTERSPEC filters[] = {
            { filterLabel, filterPattern },
            { L"All files (*.*)", L"*.*" },
        };
        dlg->SetFileTypes(2, filters);
        // Set initial folder if the caller provided one and it exists on disk.
        if (initialDirAbs && initialDirAbs[0] != L'\0') {
            IShellItem* folder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initialDirAbs, nullptr,
                                                      IID_PPV_ARGS(&folder)))) {
                dlg->SetFolder(folder);
                folder->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(nullptr))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR wpath = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wpath)) && wpath) {
                    int len = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, nullptr, 0, nullptr, nullptr);
                    if (len > 1) {
                        std::string s((size_t)(len - 1), '\0');
                        WideCharToMultiByte(CP_UTF8, 0, wpath, -1, s.data(), len, nullptr, nullptr);
                        outPath = s; ok = true;
                    }
                    CoTaskMemFree(wpath);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(hrInit)) CoUninitialize();
    return ok;
}

}
