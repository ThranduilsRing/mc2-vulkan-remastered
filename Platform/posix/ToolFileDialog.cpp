#include "../ToolFileDialog.hpp"

namespace fs = std::filesystem;
namespace mc2::platform {
fs::path FileDialogExeDir() { return fs::current_path(); }
bool PickToolFile(std::string&, const wchar_t*, const wchar_t*, const wchar_t*) { return false; }
}
