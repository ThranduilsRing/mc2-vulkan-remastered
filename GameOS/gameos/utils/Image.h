#pragma once
// A small CPU-side image: one tightly packed pixel buffer, top row first.
#include "mc2_czstring.h"
#include <stdio.h>
#include <cstddef>
#include <memory>
#include <utility>

enum FORMAT
{
    FORMAT_NONE,
    FORMAT_A8,
    FORMAT_I8,
    FORMAT_RGB8,
    FORMAT_RGBA8,
};

// Bytes one pixel takes in the given format; 0 for FORMAT_NONE (and unknown values).
inline int getBytesPerPixel(FORMAT format)
{
    switch (format) {
    case FORMAT_A8:
    case FORMAT_I8:
        return 1;
    case FORMAT_RGB8:
        return 3;
    case FORMAT_RGBA8:
        return 4;
    default:
        return 0;
    }
}

struct Image
{
public:
    Image() = default;
    Image(const Image &) = delete;
    Image &operator=(const Image &) = delete;
    Image(Image &&other) noexcept
        : pixels(std::move(other.pixels)),
          width(std::exchange(other.width, 0)),
          height(std::exchange(other.height, 0)),
          format(std::exchange(other.format, FORMAT_NONE))
    {
    }
    Image &operator=(Image &&other) noexcept
    {
        if (this != &other) {
            pixels = std::move(other.pixels);
            width = std::exchange(other.width, 0);
            height = std::exchange(other.height, 0);
            format = std::exchange(other.format, FORMAT_NONE);
        }
        return *this;
    }

    // Allocates a new buffer (contents undefined) and returns it.
    // Returns null, leaving the image empty, for a bad size or format.
    unsigned char *create(FORMAT newFormat, int w, int h);
    // Back to an empty 0 x 0 image.
    void clear();

    // Picks the loader from the file name's extension (any letter case).
    bool loadFromFile(mc2::czstring path);

    bool loadTGA(mc2::czstring path);
    bool loadBMP(mc2::czstring path);
    bool loadPNG(mc2::czstring path);
    bool loadJPG(mc2::czstring path);
    // These read from the current position and always close the file.
    auto loadTGA(FILE *file) -> bool;
    auto loadBMP(FILE *file) -> bool;
    bool loadTGA(const unsigned char *data, size_t length);
    bool loadPNG(const unsigned char *data, size_t length);

    int getWidth() const { return static_cast<int>(width); }
    int getHeight() const { return static_cast<int>(height); }
    FORMAT getFormat() const { return this->format; }
    unsigned char *getPixels() const { return pixels.get(); }

private:
    // PNG and JPG decoding lives in the platform files.
    bool loadWIC(mc2::czstring path);
    bool loadWICFromMemory(const unsigned char *data, size_t length);

    std::unique_ptr<unsigned char[]> pixels;
    long width = 0;
    long height = 0;
    FORMAT format = FORMAT_NONE;
};
