// terrain_sun_vbo.slang -- float load through a device address, for the ray-traced sun-shadow cutout test.
// WHAT: the GLSL bridge cannot declare a buffer_reference block, so the prop vertex buffer (a buffer device address) is read here.
module terrain_sun_vbo;

public float sunVboLoad(uint2 address, uint index)
{
    uint64_t a = ((uint64_t)address.y << 32) | (uint64_t)address.x;
    return ((float*)a)[index];
}
