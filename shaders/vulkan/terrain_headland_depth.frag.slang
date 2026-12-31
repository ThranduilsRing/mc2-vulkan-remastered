#ifdef MC2_CLIFF_LIST
#include "include/terrain_frame_ubo_vk_set0.slang"
[[vk::binding(10, 0)]] StructuredBuffer<float> heightsFine;
#endif
#include "terrain/headland_cut.slang"

[shader("fragment")]
void main([[vk::location(0)]] float3 worldPos, [[vk::location(1)]] float share) {
    if (share >= 0 && headlandCut(worldPos.xy)) discard;
}
