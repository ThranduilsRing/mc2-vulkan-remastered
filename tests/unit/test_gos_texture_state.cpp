// gosTexture behaviour pinned from its public interface: naming, content serial, RGBA mirror publication and the
// Lock / Unlock round trip. Written against the call sites only; it must hold for any implementation of the class.
#include "gameos.hpp"
#include "gameos_graphics_internal.h"

#include "doctest.h"

#include <cstdint>
#include <vector>

namespace {
std::vector<uint8_t> ramp(int w, int h)
{
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = static_cast<uint8_t>(i * 7 + 3);
    return px;
}
} // namespace

TEST_CASE("gosTexture: source name prefers the file, then the texture name, then a placeholder")
{
    gosTexture fromFile(gos_Texture_Solid, "tex/a.tga", 0, nullptr, 0, false);
    CHECK(std::string(fromFile.sourceName()) == "tex/a.tga");
    gosTexture named(gos_Texture_Solid, 0, 4, 4, "mine");
    CHECK(std::string(named.sourceName()) == "mine");
    gosTexture anon(gos_Texture_Solid, 0, 4, 4, nullptr);
    CHECK(std::string(anon.sourceName()) == "<unnamed>");
}

TEST_CASE("gosTexture: texture info reports the requested size and format")
{
    gosTexture t(gos_Texture_Alpha, 0, 8, 3, "info");
    gosTextureInfo info{};
    t.getTextureInfo(&info);
    CHECK(info.width_ == 8);
    CHECK(info.height_ == 3);
    CHECK(info.format_ == gos_Texture_Alpha);
}

TEST_CASE("gosTexture: content serial starts at zero and counts mutations")
{
    gosTexture t(gos_Texture_Solid, 0, 2, 2, "serial");
    CHECK(t.getContentSerial() == 0);
    t.markContentMutated();
    t.markContentMutated();
    CHECK(t.getContentSerial() == 2);
}

TEST_CASE("gosTexture: generation counter advances on construction of cooked textures, mirror writes and destruction")
{
    const uint64_t g0 = gosTexture::texelGeneration;
    {
        gosTexture t(gos_Texture_Solid, 0, 2, 2, "gen");
        CHECK(gosTexture::texelGeneration == g0);
        const auto px = ramp(2, 2);
        t.setRgbaMirror(2, 2, TF_RGBA8, px.data());
        CHECK(gosTexture::texelGeneration == g0 + 1);
    }
    CHECK(gosTexture::texelGeneration == g0 + 2);
}

TEST_CASE("gosTexture: RGBA8 mirror is a byte copy and matches only the texture's own size")
{
    gosTexture t(gos_Texture_Solid, 0, 2, 2, "mirror");
    CHECK_FALSE(t.hasRgbaMirror());
    const auto px = ramp(2, 2);
    t.setRgbaMirror(2, 2, TF_RGBA8, px.data());
    REQUIRE(t.hasRgbaMirror());
    REQUIRE(t.getRgbaMirror());
    CHECK(*t.getRgbaMirror() == px);
    t.setRgbaMirror(4, 1, TF_RGBA8, ramp(4, 1).data());
    CHECK_FALSE(t.hasRgbaMirror());   // 4x1 does not match the 2x2 texture
}

TEST_CASE("gosTexture: RGB8 mirror gains an opaque alpha channel")
{
    gosTexture t(gos_Texture_Solid, 0, 2, 1, "rgb");
    const uint8_t rgb[6] = {1, 2, 3, 4, 5, 6};
    t.setRgbaMirror(2, 1, TF_RGB8, rgb);
    REQUIRE(t.hasRgbaMirror());
    const std::vector<uint8_t> want = {1, 2, 3, 255, 4, 5, 6, 255};
    CHECK(*t.getRgbaMirror() == want);
}

TEST_CASE("gosTexture: bad mirror input clears the mirror")
{
    gosTexture t(gos_Texture_Solid, 0, 2, 2, "bad");
    const auto px = ramp(2, 2);
    t.setRgbaMirror(2, 2, TF_RGBA8, px.data());
    REQUIRE(t.hasRgbaMirror());
    t.setRgbaMirror(2, 2, TF_RGBA8, nullptr);
    CHECK_FALSE(t.hasRgbaMirror());
    t.setRgbaMirror(2, 2, TF_RGBA8, px.data());
    t.setRgbaMirror(0, 2, TF_RGBA8, px.data());
    CHECK_FALSE(t.hasRgbaMirror());
    t.setRgbaMirror(2, 2, TF_RGBA8, px.data());
    t.setRgbaMirror(2, 2, TF_NONE, px.data());   // a format the mirror cannot hold
    CHECK_FALSE(t.hasRgbaMirror());
}

TEST_CASE("gosTexture: adopting texels needs exactly w*h*4 bytes")
{
    gosTexture t(gos_Texture_Solid, 0, 2, 2, "adopt");
    t.adoptRgbaMirror(2, 2, ramp(2, 2));
    CHECK(t.hasRgbaMirror());
    t.adoptRgbaMirror(2, 2, std::vector<uint8_t>(15));
    CHECK_FALSE(t.hasRgbaMirror());
}

TEST_CASE("gosTexture: Lock hands back BGRA of the mirror, Unlock of a writable lock republishes it as RGBA")
{
    gosTexture t(gos_Texture_Solid, 0, 2, 1, "lock");
    const uint8_t rgba[8] = {10, 20, 30, 40, 50, 60, 70, 80};
    t.setRgbaMirror(2, 1, TF_RGBA8, rgba);
    int pitch = 0;
    BYTE* p = t.Lock(0, false, &pitch);
    REQUIRE(p != nullptr);
    CHECK(pitch == 2);
    CHECK(p[0] == 30); CHECK(p[1] == 20); CHECK(p[2] == 10); CHECK(p[3] == 40);
    CHECK(p[4] == 70); CHECK(p[5] == 60); CHECK(p[6] == 50); CHECK(p[7] == 80);
    p[0] = 1; p[1] = 2; p[2] = 3; p[3] = 4;   // B G R A
    const uint32_t before = t.getContentSerial();
    t.Unlock();
    CHECK(t.getContentSerial() == before + 1);
    REQUIRE(t.hasRgbaMirror());
    const auto& m = *t.getRgbaMirror();
    CHECK(m[0] == 3); CHECK(m[1] == 2); CHECK(m[2] == 1); CHECK(m[3] == 4);
    CHECK(m[4] == 50); CHECK(m[5] == 60); CHECK(m[6] == 70); CHECK(m[7] == 80);
}

TEST_CASE("gosTexture: a read-only Lock leaves the content untouched")
{
    gosTexture t(gos_Texture_Solid, 0, 1, 1, "ro");
    const uint8_t rgba[4] = {9, 8, 7, 6};
    t.setRgbaMirror(1, 1, TF_RGBA8, rgba);
    int pitch = 0;
    BYTE* p = t.Lock(0, true, &pitch);
    p[0] = 0;
    const uint32_t before = t.getContentSerial();
    t.Unlock();
    CHECK(t.getContentSerial() == before);
    CHECK((*t.getRgbaMirror())[0] == 9);
}

TEST_CASE("gosTexture: a texture with no texels locks to zeroes")
{
    gosTexture t(gos_Texture_Solid, 0, 2, 2, "empty");
    int pitch = 0;
    BYTE* p = t.Lock(0, true, &pitch);
    for (int i = 0; i < 16; ++i)
        CHECK(p[i] == 0);
    t.Unlock();
}

TEST_CASE("gosTexture: constructing from memory keeps a private copy of the compressed bytes")
{
    uint8_t src[4] = {1, 2, 3, 4};
    gosTexture t(gos_Texture_Solid, "mem.tga", 0, src, 4, true);
    src[0] = 99;   // must not be seen by the texture; destruction frees its own copy
    CHECK(std::string(t.sourceName()) == "mem.tga");
}

TEST_CASE("gosTexture: the lock pitch is the width in pixels and every texel is readable")
{
    gosTexture t(gos_Texture_Solid, 0, 5, 3, "oblong");
    int pitch = 0;
    const BYTE* p = t.Lock(0, true, &pitch);
    REQUIRE(p != nullptr);
    CHECK(pitch == 5);
    int nonZero = 0;
    for (int i = 0; i < 5 * 3 * 4; ++i)
        nonZero += p[i] != 0;
    CHECK(nonZero == 0);
    t.Unlock();
}

TEST_CASE("gosTexture: a texture can be locked again after Unlock, and only writable locks count as a change")
{
    gosTexture t(gos_Texture_Solid, 0, 5, 3, "relock");
    int pitch = 0;
    for (int round = 0; round < 2; ++round) {
        t.Lock(0, true, &pitch);
        t.Unlock();
        CHECK(t.getContentSerial() == 0);
    }
    for (uint32_t round = 1; round <= 2; ++round) {
        t.Lock(0, false, &pitch);
        t.Unlock();
        CHECK(t.getContentSerial() == round);
    }
}

TEST_CASE("gosTexture: a const texture reports its info")
{
    const gosTexture t(gos_Texture_Alpha, 0, 5, 3, "const");
    gosTextureInfo info{};
    t.getTextureInfo(&info);
    CHECK(info.format_ == gos_Texture_Alpha);
    CHECK(info.width_ == 5);
    CHECK(info.height_ == 3);
}

TEST_CASE("gosTexture: a file texture without name and bytes is valid and changes no texels")
{
    const uint64_t generation = gosTexture::texelGeneration;
    gosTexture t(gos_Texture_Solid, nullptr, 0, nullptr, 0, false);
    CHECK(t.getContentSerial() == 0);
    CHECK(gosTexture::texelGeneration == generation);
    CHECK(std::string(t.sourceName()) == "<unnamed>");
}

TEST_CASE("gosTexture: both constructors keep the mipmap hint")
{
    const struct { DWORD hints; bool mipmaps; } cases[] = {
        {0, false}, {gosHint_MipmapFilter0, true}, {gosHint_MipmapFilter0 | gosHint_DisableMipmap, false}};
    for (const auto& c : cases) {
        CAPTURE(c.hints);
        CHECK(gosTexture(gos_Texture_Solid, "a.tga", c.hints, nullptr, 0, false).wantsMipmaps() == c.mipmaps);
        CHECK(gosTexture(gos_Texture_Solid, c.hints, 4, 4, "blank").wantsMipmaps() == c.mipmaps);
    }
}
