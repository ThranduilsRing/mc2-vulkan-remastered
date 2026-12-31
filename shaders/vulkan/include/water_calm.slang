// water_calm.slang -- how much of the sea's wind waves a piece of water keeps. Plain arithmetic, so the shader (water_geom.frag) and
// tests/unit/test_shader_contract_harness.cpp read the same lines (the test defines WATER_CALM_FN as inline).
#ifndef WATER_CALM_FN
#define WATER_CALM_FN
#endif
// openSea: 1 on the open sea, 0 on lakes and rivers. river: 0..1, how much of a river it is. An atoll sea keeps all.
WATER_CALM_FN float waterCalm(float openSea, float river, bool atoll) {
    if (atoll) return 1.0f;
    float inland = 0.15f + (0.4f - 0.15f) * river;
    return inland + (1.0f - inland) * openSea;
}
