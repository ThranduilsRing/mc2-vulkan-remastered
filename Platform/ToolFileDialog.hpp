#pragma once
#include <filesystem>
#include <string>

namespace mc2::platform {
std::filesystem::path FileDialogExeDir();
bool PickToolFile(std::string& path, const wchar_t* label, const wchar_t* pattern,
                  const wchar_t* initialDirectory);
}
