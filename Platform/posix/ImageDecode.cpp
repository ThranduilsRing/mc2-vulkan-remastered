#include "utils/Image.h"
#include <cstring>
#include <memory>
#include <climits>
#include "platform_io.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../../3rdparty/stb/stb_image.h"

bool Image::loadWICFromMemory(const unsigned char* mem, size_t len)
{
    clear();
    if (!mem || len == 0 || len > INT_MAX) return false;
    int w = 0, h = 0, channels = 0;
    auto* decoded = stbi_load_from_memory(mem, static_cast<int>(len), &w, &h, &channels, 4);
    if (!decoded) return false;
    auto* destination = create(FORMAT_RGBA8, w, h);
    std::memcpy(destination, decoded, static_cast<size_t>(w) * h * 4);
    stbi_image_free(decoded);
    return true;
}

bool Image::loadWIC(mc2::czstring fileName)
{
    clear();
    if (!fileName || !fileName[0]) return false;
    int w = 0, h = 0, channels = 0;
    auto* decoded = stbi_load(mc2_native_path(fileName).c_str(), &w, &h, &channels, 4);
    if (!decoded) return false;
    auto* destination = create(FORMAT_RGBA8, w, h);
    std::memcpy(destination, decoded, static_cast<size_t>(w) * h * 4);
    stbi_image_free(decoded);
    return true;
}
