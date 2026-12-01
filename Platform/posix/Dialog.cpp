#include "Platform/Dialog.hpp"
namespace mc2::platform {
// Fatal text is logged by the caller; POSIX does not open a modal crash dialog.
void ShowNativeFatalDialog(const char*) {}
}
