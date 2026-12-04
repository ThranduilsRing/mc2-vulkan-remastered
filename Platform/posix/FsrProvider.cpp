#include "../../RenderCore/UpscalerProvider.h"

namespace mc2vk {
// The FidelityFX runtime used by the game ships as a Windows DLL.
RenderCore::IUpscalerProvider* fsrUpscaler() { return nullptr; }
}
